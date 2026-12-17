#pragma once

#include "amxxmodule.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

static const cell GUARD_VALUE = (cell)0xDEADBEEF;
static const size_t GUARD_CELLS = 16;

static std::vector<cell> g_mem(1 << 22);
static size_t g_top = 1;
static std::map<std::string, AMX_NATIVE> g_natives;
static std::map<std::string, std::string> g_localinfo;
static std::set<std::string> g_libraries;
static int g_errors = 0, g_overruns = 0;
static AMX g_amx = {};
static int *const g_counts = static_cast<int *>(mmap(nullptr, 2 * sizeof(int), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
static int &g_pass = g_counts[0], &g_fail = g_counts[1];
static std::string g_lastError;

struct Event {
	int state;
	cell query;
	std::string error;
	int errcode;
	std::vector<cell> data;
	float time;
};

typedef std::function<void(const Event &)> Handler;

static std::map<std::string, Handler> g_publics;
static std::map<int, Handler> g_forwards;
static int g_nextForward = 1;

struct Module {
	void (*giveFnptrs)(enginefuncs_t *, globalvars_t *);
	int (*metaQuery)(const char *, plugin_info_t **, mutil_funcs_t *);
	int (*metaAttach)(PLUG_LOADTIME, META_FUNCTIONS *, meta_globals_t *, gamedll_funcs_t *);
	int (*query)(int *, amxx_module_info_s *);
	int (*attach)(PFN_REQ_FNPTR);
	int (*detach)();
	int (*pluginsLoaded)();
	void (*pluginsUnloading)();
	void (*pluginsUnloaded)();
};

static Module g_module;
static globalvars_t g_globals;
static DLL_FUNCTIONS g_dllTable;

static void ok(const std::string &name, bool cond)
{
	if (cond) { g_pass++; printf("[PASS] %s\n", name.c_str()); }
	else { g_fail++; printf(g_lastError.empty() ? "[FAIL] %s\n" : "[FAIL] %s (last error: %s)\n", name.c_str(), g_lastError.c_str()); }
}

static void eq(const std::string &name, const std::string &got, const std::string &want)
{
	ok(name, got == want);
	if (got != want) printf("   got=%s\n  want=%s\n", got.c_str(), want.c_str());
}

static cell *GetAddr(AMX *, cell off) { return &g_mem[(size_t)off / sizeof(cell)]; }

static int SetStr(AMX *, cell off, const char *src, int max)
{
	cell *d = GetAddr(nullptr, off);
	int i = 0;
	for (; max-- && src[i]; ++i) d[i] = (unsigned char)src[i];
	d[i] = 0;
	return i;
}

static char *GetStr(AMX *, cell off, int id, int *len)
{
	static char buf[4][16384];
	const cell *s = GetAddr(nullptr, off);
	int i = 0;
	for (; s[i] && i < 16383; ++i) buf[id][i] = (char)s[i];
	buf[id][i] = 0;
	if (len) *len = i;
	return buf[id];
}

static char *FormatStr(AMX *, cell *params, int start, int *len)
{
	static char buf[4096];
	std::string out;
	int arg = start + 1;
	for (const cell *s = GetAddr(nullptr, params[start]); *s; ++s) {
		if (s[0] == '%' && s[1] == 's' && arg <= params[0] / (int)sizeof(cell)) {
			for (const cell *v = GetAddr(nullptr, params[arg++]); *v; ++v) out.push_back((char)*v);
			++s;
		} else {
			out.push_back((char)*s);
		}
	}
	int i = (int)std::min(out.size(), sizeof(buf) - 1);
	memcpy(buf, out.data(), i);
	buf[i] = 0;
	if (len) *len = i;
	return buf;
}

static void LogErr(AMX *, int, const char *fmt, ...)
{
	char buf[1024];
	va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
	g_errors++; g_lastError = buf;
}

static void Print(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
	printf("\n");
}

static int AddNat(const AMX_NATIVE_INFO *list)
{
	for (; list->name; ++list) g_natives[list->name] = list->func;
	return 1;
}

static int RegisterForwardByName(AMX *, const char *name, ...)
{
	auto it = g_publics.find(name);
	if (it == g_publics.end()) return -1;
	g_forwards[g_nextForward] = it->second;
	return g_nextForward++;
}

static void UnregisterForward(int id) { g_forwards.erase(id); }

static std::vector<cell> g_prepared;
static cell PrepareCells(cell *ptr, unsigned int size) { g_prepared.assign(ptr, ptr + size); return 0; }

static int ExecForward(int id, ...)
{
	Event e;
	va_list ap;
	va_start(ap, id);
	e.state = va_arg(ap, cell);
	e.query = va_arg(ap, cell);
	e.error = va_arg(ap, const char *);
	e.errcode = va_arg(ap, cell);
	va_arg(ap, cell);
	cell size = va_arg(ap, cell);
	cell time = va_arg(ap, cell);
	va_end(ap);
	memcpy(&e.time, &time, sizeof e.time);
	e.data.assign(g_prepared.begin(), g_prepared.begin() + size);
	auto it = g_forwards.find(id);
	if (it == g_forwards.end()) { g_lastError = "unknown forward"; g_errors++; return 0; }
	Handler handler = it->second;
	handler(e);
	return 0;
}

static const char *LocalInfo(const char *name, const char *def)
{
	auto it = g_localinfo.find(name);
	return it == g_localinfo.end() || it->second.empty() ? def : it->second.c_str();
}

static int FindLib(const char *name, LibType) { return (int)g_libraries.count(name); }
static size_t AddLib(const char *name, LibType, void *) { g_libraries.insert(name); return 1; }
static size_t RemoveLib(void *) { g_libraries.clear(); return 1; }
static int Reregister(AMX *, AMX_NATIVE_INFO *, int) { return 1; }
static void *g_driverFuncs = nullptr;
static void *RegisterEx(void *pfn, const char *) { void *prev = g_driverFuncs; g_driverFuncs = pfn; return prev; }
static cell FromReal(REAL x) { cell c; memcpy(&c, &x, sizeof c); return c; }
static REAL ToReal(cell x) { REAL r; memcpy(&r, &x, sizeof r); return r; }
static int Stub() { return 0; }

static void *Request(const char *name)
{
	static const std::map<std::string, void *> table = {
		{ "GetAmxAddr", (void *)GetAddr }, { "SetAmxString", (void *)SetStr }, { "GetAmxString", (void *)GetStr },
		{ "FormatAmxString", (void *)FormatStr }, { "LogError", (void *)LogErr }, { "Log", (void *)Print },
		{ "PrintSrvConsole", (void *)Print }, { "AddNatives", (void *)AddNat },
		{ "RegisterSPForwardByName", (void *)RegisterForwardByName }, { "UnregisterSPForward", (void *)UnregisterForward },
		{ "PrepareCellArray", (void *)PrepareCells }, { "ExecuteForward", (void *)ExecForward },
		{ "GetLocalInfo", (void *)LocalInfo }, { "FindLibrary", (void *)FindLib }, { "AddLibraries", (void *)AddLib },
		{ "RemoveLibraries", (void *)RemoveLib }, { "AmxReregister", (void *)Reregister },
		{ "RegisterFunctionEx", (void *)RegisterEx }, { "RealToCell", (void *)FromReal }, { "CellToReal", (void *)ToReal },
	};
	auto it = table.find(name);
	if (it != table.end()) return it->second;
	if (!strcmp(name, "GetSqlFuncs")) return g_driverFuncs;
	if (!strcmp(name, "GetDbDriver")) return nullptr;
	return (void *)Stub;
}

static void MetaLog(plid_t, const char *, ...) {}
static float EngineCvar(const char *) { return 0.0f; }
static char *EngineInfoBuffer(edict_t *) { static char buf[1]; return buf; }
static char *EngineInfoValue(char *, const char *key) { return (char *)LocalInfo(key, ""); }

struct Arg {
	enum Kind { Int, Str, Buf, Cells } kind;
	cell value; std::string s; size_t size; std::vector<cell> cells;
	Arg(int v) : kind(Int), value(v), size(0) {}
	Arg(const char *v) : kind(Str), value(0), s(v), size(0) {}
	Arg(const std::string &v) : kind(Str), value(0), s(v), size(0) {}
	static Arg buf(size_t n) { Arg a(0); a.kind = Buf; a.size = n; return a; }
	static Arg raw(const std::vector<cell> &c) { Arg a(0); a.kind = Cells; a.cells = c; return a; }
};

static Arg B(size_t n) { return Arg::buf(n); }

static cell Alloc(size_t cells) { cell off = (cell)(g_top * sizeof(cell)); g_top += cells; return off; }

struct Call {
	cell ret;
	int errors;
	bool guardsOk = true;
	std::vector<std::vector<cell>> outs;
	std::string out(size_t i) const
	{
		std::string r;
		for (cell c : outs[i]) { if (!c) break; r.push_back((char)c); }
		return r;
	}
	cell num(size_t i) const { return outs[i][0]; }
	float real(size_t i) const { float f; memcpy(&f, &outs[i][0], sizeof f); return f; }
};

static Call InvokeV(const char *name, const std::vector<Arg> &args)
{
	size_t base = g_top;
	auto it = g_natives.find(name);
	if (it == g_natives.end()) { printf("missing native %s\n", name); exit(1); }
	std::vector<cell> params(1 + args.size());
	params[0] = (cell)(args.size() * sizeof(cell));
	std::vector<std::pair<cell, size_t>> bufs;
	size_t i = 1;
	for (const Arg &a : args) {
		if (a.kind == Arg::Int) {
			params[i] = a.value;
		} else if (a.kind == Arg::Str) {
			params[i] = Alloc(a.s.size() + 1);
			SetStr(nullptr, params[i], a.s.c_str(), (int)a.s.size());
		} else if (a.kind == Arg::Cells) {
			params[i] = Alloc(a.cells.size() + 1);
			for (size_t k = 0; k < a.cells.size(); ++k) GetAddr(nullptr, params[i])[k] = a.cells[k];
			bufs.push_back({ params[i], a.cells.size() });
			for (size_t g = 0; g < 1; ++g) GetAddr(nullptr, params[i])[a.cells.size()] = GUARD_VALUE;
		} else {
			params[i] = Alloc(a.size + GUARD_CELLS);
			cell *p = GetAddr(nullptr, params[i]);
			p[0] = 0;
			for (size_t k = 1; k < a.size; ++k) p[k] = 0x7F7F7F7F;
			for (size_t g = 0; g < GUARD_CELLS; ++g) p[a.size + g] = GUARD_VALUE;
			bufs.push_back({ params[i], a.size });
		}
		++i;
	}
	Call c;
	int before = g_errors;
	c.ret = it->second(&g_amx, params.data());
	c.errors = g_errors - before;
	for (const auto &b : bufs) {
		cell *p = GetAddr(nullptr, b.first);
		if (p[b.second] != GUARD_VALUE) { c.guardsOk = false; g_overruns++; }
		c.outs.push_back(std::vector<cell>(p, p + b.second));
	}
	g_top = base;
	return c;
}

static Call Invoke(const char *name, std::initializer_list<Arg> args) { return InvokeV(name, std::vector<Arg>(args)); }

static void Frame()
{
	g_globals.time += 0.03f;
	g_dllTable.pfnStartFrame();
}

static bool WaitFor(const std::function<bool()> &done, int ms = 15000)
{
	for (int i = 0; i < ms && !done(); ++i) { Frame(); usleep(1000); }
	return done();
}

static void MapStart() { g_module.pluginsLoaded(); }
static void MapEnd() { g_module.pluginsUnloading(); g_module.pluginsUnloaded(); }

#ifdef MODULE_LINKED
C_DLLEXPORT void WINAPI GiveFnptrsToDll(enginefuncs_t *, globalvars_t *);
C_DLLEXPORT int AMXX_Query(int *, amxx_module_info_s *);
C_DLLEXPORT int AMXX_Attach(PFN_REQ_FNPTR);
C_DLLEXPORT int AMXX_Detach();
C_DLLEXPORT int AMXX_PluginsLoaded();
C_DLLEXPORT void AMXX_PluginsUnloading();
C_DLLEXPORT void AMXX_PluginsUnloaded();

static bool LoadModule(const char *)
{
	g_module = { GiveFnptrsToDll, Meta_Query, Meta_Attach, AMXX_Query, AMXX_Attach, AMXX_Detach, AMXX_PluginsLoaded, AMXX_PluginsUnloading, AMXX_PluginsUnloaded };
	return true;
}
#else
template <class F>
static bool Sym(void *lib, const char *name, F &fn)
{
	fn = reinterpret_cast<F>(dlsym(lib, name));
	if (!fn) printf("missing export %s\n", name);
	return fn != nullptr;
}

static bool LoadModule(const char *path)
{
	void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!lib) { printf("dlopen: %s\n", dlerror()); return false; }
	return Sym(lib, "GiveFnptrsToDll", g_module.giveFnptrs) && Sym(lib, "Meta_Query", g_module.metaQuery)
	    && Sym(lib, "Meta_Attach", g_module.metaAttach) && Sym(lib, "AMXX_Query", g_module.query)
	    && Sym(lib, "AMXX_Attach", g_module.attach) && Sym(lib, "AMXX_Detach", g_module.detach)
	    && Sym(lib, "AMXX_PluginsLoaded", g_module.pluginsLoaded) && Sym(lib, "AMXX_PluginsUnloading", g_module.pluginsUnloading)
	    && Sym(lib, "AMXX_PluginsUnloaded", g_module.pluginsUnloaded);
}
#endif

static bool MockInit(const char *path)
{
	static enginefuncs_t engine;
	static mutil_funcs_t mutil;
	static META_FUNCTIONS meta;
	static meta_globals_t metaGlobals;
	static gamedll_funcs_t gamedll;
	plugin_info_t *info = nullptr;

	setvbuf(stdout, nullptr, _IOLBF, 0);
	mutil.pfnLogConsole = MetaLog;
	mutil.pfnLogMessage = MetaLog;
	mutil.pfnLogError = MetaLog;
	mutil.pfnLogDeveloper = MetaLog;
	engine.pfnCVarGetFloat = EngineCvar;
	engine.pfnGetInfoKeyBuffer = EngineInfoBuffer;
	engine.pfnInfoKeyValue = EngineInfoValue;
	g_globals.time = 1.0f;
	g_amx.stp = 16384 * sizeof(cell);
	if (!LoadModule(path)) return false;
	g_module.giveFnptrs(&engine, &g_globals);
	if (g_module.attach(Request) != AMXX_OK) return false;
	if (!g_module.metaQuery(META_INTERFACE_VERSION, &info, &mutil)) return false;
	if (!g_module.metaAttach(PT_STARTUP, &meta, &metaGlobals, &gamedll)) return false;
	int version = INTERFACE_VERSION;
	return meta.pfnGetEntityAPI2(&g_dllTable, &version) && g_dllTable.pfnStartFrame;
}
