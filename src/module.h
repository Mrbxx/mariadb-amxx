// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#pragma once

#include "amxxmodule.h"
#include "driver.h"
#include "handles.h"

#include <string>

struct AmxQueryInfo {
	SourceMod::IQuery *pQuery = nullptr;
	SourceMod::QueryInfo info = {};
	char error[255] = "";
	const char *opt_ptr = nullptr;
};

struct SQL_Connection {
	std::string host;
	std::string user;
	std::string pass;
	std::string db;
	std::string charset;
	unsigned int port = 0;
	unsigned int max_timeout = 0;
};

template <AMX_NATIVE F, int N>
cell AMX_NATIVE_CALL Checked(AMX *amx, cell *params)
{
	if (params[0] < (cell)(N * sizeof(cell))) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Native expects %d arguments, got %d", N, (int)(params[0] / (cell)sizeof(cell)));
		return 0;
	}
	return F(amx, params);
}

void SplitHostPort(const char *address, std::string &host, unsigned int &port);
std::string ReadText(AMX *amx, cell address);
bool FormatText(AMX *amx, cell *params, int format, std::string &text);
bool FormatQuery(AMX *amx, cell *params, int format, std::string &text);
size_t CutText(const char *text, size_t len, size_t max);
cell SetText(AMX *amx, cell address, const char *text, cell max);
SourceMod::IDatabase *ConnectPlugin(const SourceMod::DatabaseInfo &info, int *errcode, char *error, size_t maxlength);

extern AMX_NATIVE_INFO g_BaseSqlNatives[];
extern AMX_NATIVE_INFO g_ThreadSqlNatives[];
extern AMX_NATIVE_INFO g_OldCompatNatives[];
