// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "module.h"

#include <cstdlib>
#include <cstring>

using namespace SourceMod;

namespace {

struct OldDb {
	IDatabase *db = nullptr;
	char error[255] = "";
	int errcode = 0;
};

struct OldResult {
	IQuery *query;
	IResultSet *rs;
	bool firstCall;
};

void FreeOldDb(void *p)
{
	OldDb *old = static_cast<OldDb *>(p);
	old->db->FreeHandle();
	delete old;
}

void FreeOldResult(void *p)
{
	OldResult *old = static_cast<OldResult *>(p);
	old->query->FreeHandle();
	delete old;
}

OldDb *LookupDb(AMX *amx, cell handle)
{
	OldDb *old = static_cast<OldDb *>(GetHandle(handle, Handle_OldDb));
	if (!old)
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid DBI handle %d", handle);
	return old;
}

OldResult *LookupResult(AMX *amx, cell handle)
{
	OldResult *old = static_cast<OldResult *>(GetHandle(handle, Handle_OldResult));
	if (!old)
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid DBI result handle %d", handle);
	return old;
}

cell AMX_NATIVE_CALL dbi_connect(AMX *amx, cell *params)
{
	int len;
	std::string host, user, pass, name;
	DatabaseInfo info;
	SplitHostPort(MF_GetAmxString(amx, params[1], 0, &len), host, info.port);
	user = MF_GetAmxString(amx, params[2], 0, &len);
	pass = MF_GetAmxString(amx, params[3], 0, &len);
	name = MF_GetAmxString(amx, params[4], 0, &len);
	info.host = host.c_str();
	info.user = user.c_str();
	info.pass = pass.c_str();
	info.database = name.c_str();

	char error[512] = "";
	int errcode = 0;
	IDatabase *db = ConnectPlugin(info, &errcode, error, sizeof(error));
	if (!db) {
		SetText(amx, params[5], error, params[6]);
		return 0;
	}

	OldDb *old = new OldDb;
	old->db = db;
	return MakeHandle(old, Handle_OldDb, FreeOldDb);
}

cell RunQuery(AMX *amx, cell *params, int format, cell *affected)
{
	if (affected)
		*affected = -1;

	OldDb *old = LookupDb(amx, params[1]);
	std::string text;
	if (!old || !FormatQuery(amx, params, format, text))
		return -1;

	QueryInfo info;
	IQuery *query = old->db->PrepareQuery(text.c_str());

	old->error[0] = '\0';
	old->errcode = 0;
	if (!query->Execute2(&info, old->error, sizeof(old->error))) {
		old->errcode = info.errorcode;
		query->FreeHandle();
		return -1;
	}

	if (affected)
		*affected = static_cast<cell>(info.affected_rows);
	if (!info.rs || !info.rs->RowCount()) {
		query->FreeHandle();
		return 0;
	}

	return MakeHandle(new OldResult{ query, info.rs, true }, Handle_OldResult, FreeOldResult);
}

cell AMX_NATIVE_CALL dbi_query(AMX *amx, cell *params)
{
	return RunQuery(amx, params, 2, nullptr);
}

cell AMX_NATIVE_CALL dbi_query2(AMX *amx, cell *params)
{
	return RunQuery(amx, params, 3, MF_GetAmxAddr(amx, params[2]));
}

cell AMX_NATIVE_CALL dbi_nextrow(AMX *amx, cell *params)
{
	if (params[1] == 0)
		return 0;

	OldResult *old = LookupResult(amx, params[1]);
	if (!old)
		return 0;

	if (old->firstCall)
		old->firstCall = false;
	else
		old->rs->NextRow();
	return !old->rs->IsDone();
}

cell ReadField(AMX *amx, cell *params, IResultSet *rs, unsigned int column)
{
	const char *data = rs->GetRow()->GetString(column);
	if (!data)
		data = "";

	switch (params[0] / sizeof(cell)) {
		case 2:
			return ToInt(data);
		case 3: {
			REAL value = static_cast<REAL>(atof(data));
			*MF_GetAmxAddr(amx, params[3]) = amx_ftoc(value);
			return 1;
		}
		case 4:
			return SetText(amx, params[3], data, params[4]);
	}
	return 0;
}

cell AMX_NATIVE_CALL dbi_field(AMX *amx, cell *params)
{
	OldResult *old = LookupResult(amx, params[1]);
	if (!old || old->rs->IsDone())
		return 0;

	unsigned int column = static_cast<unsigned int>(params[2]) - 1;
	if (column >= old->rs->FieldCount()) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid column %d", params[2]);
		return 0;
	}
	return ReadField(amx, params, old->rs, column);
}

cell AMX_NATIVE_CALL dbi_result(AMX *amx, cell *params)
{
	OldResult *old = LookupResult(amx, params[1]);
	if (!old || old->rs->IsDone())
		return 0;

	int len;
	unsigned int column;
	const char *name = MF_GetAmxString(amx, params[2], 0, &len);
	if (!old->rs->FieldNameToNum(name, &column)) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Unknown column \"%s\"", name);
		return 0;
	}
	return ReadField(amx, params, old->rs, column);
}

cell AMX_NATIVE_CALL dbi_num_rows(AMX *amx, cell *params)
{
	OldResult *old = LookupResult(amx, params[1]);
	return old ? old->rs->RowCount() : 0;
}

cell AMX_NATIVE_CALL dbi_free_result(AMX *amx, cell *params)
{
	cell *handle = MF_GetAmxAddr(amx, params[1]);
	if (!*handle)
		return 1;
	if (!LookupResult(amx, *handle))
		return 0;

	FreeHandle(*handle);
	*handle = 0;
	return 1;
}

cell AMX_NATIVE_CALL dbi_close(AMX *amx, cell *params)
{
	cell *handle = MF_GetAmxAddr(amx, params[1]);
	if (!LookupDb(amx, *handle))
		return 0;

	FreeHandle(*handle);
	*handle = 0;
	return 1;
}

cell AMX_NATIVE_CALL dbi_error(AMX *amx, cell *params)
{
	OldDb *old = LookupDb(amx, params[1]);
	if (!old)
		return -1;

	SetText(amx, params[2], old->error, params[3]);
	return old->errcode;
}

cell AMX_NATIVE_CALL dbi_type(AMX *amx, cell *params)
{
	return SetText(amx, params[1], "mysql", params[2]);
}

cell AMX_NATIVE_CALL dbi_num_fields(AMX *amx, cell *params)
{
	OldResult *old = LookupResult(amx, params[1]);
	return old ? old->rs->FieldCount() : 0;
}

cell AMX_NATIVE_CALL dbi_field_name(AMX *amx, cell *params)
{
	OldResult *old = LookupResult(amx, params[1]);
	if (!old)
		return 0;

	const char *name = old->rs->FieldNumToName(static_cast<unsigned int>(params[2]) - 1);
	if (!name)
		return 0;

	SetText(amx, params[3], name, params[4]);
	return 1;
}

}

AMX_NATIVE_INFO g_OldCompatNatives[] = {
	{ "dbi_connect",     Checked<dbi_connect, 6> },
	{ "dbi_query",       Checked<dbi_query, 2> },
	{ "dbi_query2",      Checked<dbi_query2, 3> },
	{ "dbi_field",       Checked<dbi_field, 2> },
	{ "dbi_nextrow",     Checked<dbi_nextrow, 1> },
	{ "dbi_close",       Checked<dbi_close, 1> },
	{ "dbi_error",       Checked<dbi_error, 3> },
	{ "dbi_type",        Checked<dbi_type, 2> },
	{ "dbi_free_result", Checked<dbi_free_result, 1> },
	{ "dbi_num_rows",    Checked<dbi_num_rows, 1> },
	{ "dbi_result",      Checked<dbi_result, 2> },
	{ "dbi_num_fields",  Checked<dbi_num_fields, 1> },
	{ "dbi_field_name",  Checked<dbi_field_name, 4> },
	{ nullptr, nullptr },
};
