#include <amxxmodule.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_pass = 0, g_fail = 0;
std::set<std::string> g_registered;

void ok(const std::string &name, bool cond, const std::string &detail = "")
{
	if (cond) { g_pass++; printf("[PASS] %s\n", name.c_str()); }
	else { g_fail++; printf("[FAIL] %s%s%s\n", name.c_str(), detail.empty() ? "" : ": ", detail.c_str()); }
}

int AddNatives(const AMX_NATIVE_INFO *list)
{
	for (; list->name; ++list)
		g_registered.insert(list->name);
	return 0;
}

void PrintSrvConsole(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
}

int Stub() { return 0; }

void *RequestFunction(const char *name)
{
	if (!strcmp(name, "AddNatives")) return reinterpret_cast<void *>(AddNatives);
	if (!strcmp(name, "PrintSrvConsole")) return reinterpret_cast<void *>(PrintSrvConsole);
	if (!strcmp(name, "GetDbDriver")) return nullptr;
	return reinterpret_cast<void *>(Stub);
}

struct ElfInfo {
	bool parsed = false, bindNow = false, relro = false, execStack = true;
	std::vector<std::string> exported;
};

ElfInfo ReadElf(const char *path)
{
	ElfInfo info;
	std::ifstream in(path, std::ios::binary);
	std::string img((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (img.size() < sizeof(Elf32_Ehdr) || img.compare(0, 4, ELFMAG) != 0 || img[EI_CLASS] != ELFCLASS32)
		return info;
	auto at = [&](std::size_t off, std::size_t len) { return off <= img.size() && len <= img.size() - off; };
	const Elf32_Ehdr *eh = reinterpret_cast<const Elf32_Ehdr *>(img.data());
	if (!at(eh->e_phoff, (std::size_t)eh->e_phnum * sizeof(Elf32_Phdr)) || !at(eh->e_shoff, (std::size_t)eh->e_shnum * sizeof(Elf32_Shdr)))
		return info;
	const Elf32_Phdr *ph = reinterpret_cast<const Elf32_Phdr *>(img.data() + eh->e_phoff);
	for (int i = 0; i < eh->e_phnum; ++i) {
		if (ph[i].p_type == PT_GNU_RELRO) info.relro = true;
		if (ph[i].p_type == PT_GNU_STACK) info.execStack = (ph[i].p_flags & PF_X) != 0;
		if (ph[i].p_type == PT_DYNAMIC && at(ph[i].p_offset, ph[i].p_filesz))
			for (const Elf32_Dyn *d = reinterpret_cast<const Elf32_Dyn *>(img.data() + ph[i].p_offset);
			     (const char *)(d + 1) <= img.data() + ph[i].p_offset + ph[i].p_filesz && d->d_tag != DT_NULL; ++d) {
				if (d->d_tag == DT_BIND_NOW) info.bindNow = true;
				if (d->d_tag == DT_FLAGS && (d->d_un.d_val & DF_BIND_NOW)) info.bindNow = true;
				if (d->d_tag == DT_FLAGS_1 && (d->d_un.d_val & DF_1_NOW)) info.bindNow = true;
			}
	}
	const Elf32_Shdr *sh = reinterpret_cast<const Elf32_Shdr *>(img.data() + eh->e_shoff);
	for (int i = 0; i < eh->e_shnum; ++i) {
		if (sh[i].sh_type != SHT_DYNSYM || sh[i].sh_link >= eh->e_shnum) continue;
		const Elf32_Shdr &str = sh[sh[i].sh_link];
		if (!at(sh[i].sh_offset, sh[i].sh_size) || !at(str.sh_offset, str.sh_size)) return info;
		const Elf32_Sym *sym = reinterpret_cast<const Elf32_Sym *>(img.data() + sh[i].sh_offset);
		for (std::size_t k = 0; k < sh[i].sh_size / sizeof(Elf32_Sym); ++k) {
			int bind = ELF32_ST_BIND(sym[k].st_info);
			if (sym[k].st_shndx == SHN_UNDEF || (bind != STB_GLOBAL && bind != STB_WEAK) || sym[k].st_name >= str.sh_size) continue;
			info.exported.push_back(img.c_str() + str.sh_offset + sym[k].st_name);
		}
		info.parsed = true;
	}
	return info;
}

template <class F>
F Symbol(void *lib, const char *name)
{
	F fn = reinterpret_cast<F>(dlsym(lib, name));
	ok(std::string("exports ") + name, fn != nullptr);
	return fn;
}

std::set<std::string> OriginalNatives(const char *path)
{
	std::set<std::string> ours = g_registered;
	g_registered.clear();
	void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	auto attach = lib ? reinterpret_cast<int (*)(PFN_REQ_FNPTR)>(dlsym(lib, "AMXX_Attach")) : nullptr;
	if (attach)
		attach(RequestFunction);
	std::set<std::string> original = g_registered;
	g_registered = ours;
	return original;
}

}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: %s <module.so> <original module.so>\n", argv[0]);
		return 2;
	}

	void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	ok("dlopen with every symbol resolved", lib != nullptr, lib ? "" : dlerror());
	if (!lib) {
		printf("==== load check: %d passed, %d failed ====\n", g_pass, g_fail);
		return 1;
	}

	auto query = Symbol<int (*)(int *, amxx_module_info_s *)>(lib, "AMXX_Query");
	auto attach = Symbol<int (*)(PFN_REQ_FNPTR)>(lib, "AMXX_Attach");
	auto detach = Symbol<int (*)()>(lib, "AMXX_Detach");
	Symbol<int (*)(const char *)>(lib, "AMXX_CheckGame");
	Symbol<int (*)()>(lib, "AMXX_PluginsLoaded");
	Symbol<int (*)()>(lib, "AMXX_PluginsUnloading");
	Symbol<int (*)()>(lib, "AMXX_PluginsUnloaded");
	auto giveFnptrs = Symbol<void (*)(enginefuncs_t *, globalvars_t *)>(lib, "GiveFnptrsToDll");
	auto metaQuery = Symbol<int (*)(const char *, plugin_info_t **, mutil_funcs_t *)>(lib, "Meta_Query");
	Symbol<int (*)()>(lib, "Meta_Attach");
	Symbol<int (*)()>(lib, "Meta_Detach");
	ok("client library symbols stay hidden", dlsym(lib, "mysql_init") == nullptr && dlsym(lib, "SSL_new") == nullptr);
	ok("libstdc++ is linked statically", dlopen("libstdc++.so.6", RTLD_LAZY | RTLD_NOLOAD) == nullptr);
	ok("operator new is not exported", dlsym(lib, "_Znwj") == nullptr && dlsym(lib, "_Znaj") == nullptr);

	ElfInfo elf = ReadElf(argv[1]);
	ok("ELF32 dynamic symbol table parsed", elf.parsed);
	std::string extra;
	for (const std::string &name : elf.exported)
		if (name.compare(0, 5, "AMXX_") != 0 && name.compare(0, 5, "Meta_") != 0 && name != "GiveFnptrsToDll")
			extra += (extra.empty() ? "" : ", ") + name;
	ok("exports only module symbols (" + std::to_string(elf.exported.size()) + ")", elf.parsed && extra.empty(), extra);
	ok("full RELRO (GNU_RELRO and BIND_NOW)", elf.relro && elf.bindNow);
	ok("non-executable stack", !elf.execStack);

	if (query && attach && detach) {
		int version = AMXX_INTERFACE_VERSION;
		amxx_module_info_s info = {};
		ok("AMXX_Query accepts interface version 4", query(&version, &info) == AMXX_OK);
		ok("module name is " MODULE_NAME, info.name && !strcmp(info.name, MODULE_NAME));
		ok("module version is " MODULE_VERSION, info.version && !strcmp(info.version, MODULE_VERSION));
		ok("module library is " MODULE_LIBRARY, info.library && !strcmp(info.library, MODULE_LIBRARY));

		plugin_info_t *meta = nullptr;
		mutil_funcs_t mutil = {};
		static enginefuncs_t engine;
		static globalvars_t globals;
		engine.pfnCVarGetFloat = [](const char *) { return 0.0f; };
		giveFnptrs(&engine, &globals);
		ok("Metamod name is " MODULE_META, metaQuery && metaQuery(META_INTERFACE_VERSION, &meta, &mutil) && meta && !strcmp(meta->name, MODULE_META));
		ok("AMXX_Attach succeeds", attach(RequestFunction) == AMXX_OK);
		std::set<std::string> original = OriginalNatives(argv[2]);
		ok("registers exactly the natives of the original module (" + std::to_string(original.size()) + ")",
		   !original.empty() && original == g_registered);
		ok("AMXX_Detach succeeds", detach() == AMXX_OK);
	}

	dlclose(lib);
	printf("==== load check: %d passed, %d failed ====\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
