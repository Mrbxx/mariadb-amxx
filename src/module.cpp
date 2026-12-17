// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "module.h"
#include "sqlheaders.h"
#include "pool.h"
#include "worker.h"

#include <cstdlib>
#include <cstring>
#include <unistd.h>

using namespace SourceMod;

static const size_t FormatLimit = 4092;

static int g_ident = 0;

static int SetMysqlAffinity(AMX *amx)
{
	MF_AmxReRegister(amx, g_BaseSqlNatives, -1);
	MF_AmxReRegister(amx, g_ThreadSqlNatives, -1);
	return 1;
}

static SqlFunctions g_MysqlFuncs = {
	&g_Mysql,
	SetMysqlAffinity,
	nullptr
};

void SplitHostPort(const char *address, std::string &host, unsigned int &port)
{
	host = address;
	port = 0;
	std::size_t colon = host.find(':');
	if (colon != std::string::npos) {
		port = static_cast<unsigned int>(atoi(host.c_str() + colon + 1));
		host.resize(colon);
	}
}

std::string ReadText(AMX *amx, cell address)
{
	std::string text;
	for (const cell *c = MF_GetAmxAddr(amx, address); *c; c++)
		text.push_back(static_cast<char>(*c));
	return text;
}

bool FormatText(AMX *amx, cell *params, int format, std::string &text)
{
	text = ReadText(amx, params[format]);
	if (text.find('%') == std::string::npos)
		return true;
	if (text == "%s" && params[0] / static_cast<cell>(sizeof(cell)) > format) {
		text = ReadText(amx, params[format + 1]);
		return true;
	}

	int len;
	text = MF_FormatAmxString(amx, params, format, &len);
	return text.size() < FormatLimit;
}

bool FormatQuery(AMX *amx, cell *params, int format, std::string &text)
{
	if (FormatText(amx, params, format, text))
		return true;

	MF_LogError(amx, AMX_ERR_NATIVE, "The query is too long to format, AMXX cuts it at 4095 characters. Format it first and pass it as \"%%s\"");
	return false;
}

size_t CutText(const char *text, size_t len, size_t max)
{
	if (len <= max)
		return len;

	for (size_t back = 0; back <= 3 && back <= max; back++) {
		unsigned char c = static_cast<unsigned char>(text[max - back]);
		if ((c & 0xC0) == 0x80)
			continue;
		size_t size = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
		return size > back ? max - back : max;
	}
	return max;
}

cell SetText(AMX *amx, cell address, const char *text, cell max)
{
	if (max < 0)
		return 0;
	return MF_SetAmxString(amx, address, text, static_cast<int>(CutText(text, strlen(text), static_cast<size_t>(max))));
}

IDatabase *ConnectPlugin(const DatabaseInfo &info, int *errcode, char *error, size_t maxlength)
{
	Settings settings = ReadSettings();
	MysqlDatabase *db = g_Mysql.Open(info, settings, info.max_timeout, errcode, error, maxlength);
	if (db || !IsLimitError(*errcode) || !WorkerDropSessions())
		return db;

	for (int i = 0; i < 10 && !db && IsLimitError(*errcode); i++) {
		usleep(20000);
		db = g_Mysql.Open(info, settings, info.max_timeout, errcode, error, maxlength);
	}
	return db;
}

static void FreePluginHandles()
{
	FreeAllHandles(Handle_OldResult);
	FreeAllHandles(Handle_OldDb);
	FreeAllHandles(Handle_Query);
	FreeAllHandles(Handle_Database);
	FreeAllHandles(Handle_Connection);
}

void OnMetaQuery()
{
	Plugin_info.name = MODULE_META;
}

void OnAmxxAttach()
{
	if (mysql_library_init(0, nullptr, nullptr) != 0) {
		MF_Log("Unable to initialize the MariaDB client library");
		return;
	}

	MF_AddNatives(g_BaseSqlNatives);
	MF_AddNatives(g_ThreadSqlNatives);
	g_MysqlFuncs.prev = static_cast<SqlFunctions *>(MF_RegisterFunctionEx(&g_MysqlFuncs, SQL_DRIVER_FUNC));
	if (!MF_RequestFunction("GetDbDriver") && !MF_FindLibrary("SQLITE", LibType_Library)) {
		MF_AddNatives(g_OldCompatNatives);
		MF_AddLibraries("dbi", LibType_Class, &g_ident);
	}
}

void OnAmxxDetach()
{
	WorkerCancel();
	FreePluginHandles();
	MF_RemoveLibraries(&g_ident);
}

void OnPluginsLoaded()
{
	WorkerStart();
}

void OnPluginsUnloading()
{
	WorkerFinish();
}

void OnPluginsUnloaded()
{
	FreePluginHandles();
}

void StartFrame()
{
	WorkerRunCallbacks();
	RETURN_META(MRES_IGNORED);
}
