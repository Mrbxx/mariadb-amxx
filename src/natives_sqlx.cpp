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

#include <cstdlib>
#include <strings.h>
#include <vector>

using namespace SourceMod;

namespace {

void FreeConnection(void *p)
{
	delete static_cast<SQL_Connection *>(p);
}

void FreeQuery(void *p)
{
	AmxQueryInfo *query = static_cast<AmxQueryInfo *>(p);
	query->pQuery->FreeHandle();
	delete query;
}

void FreeDatabase(void *p)
{
	static_cast<IDatabase *>(p)->FreeHandle();
}

template <class T>
T *Lookup(AMX *amx, cell handle, HandleType type, const char *what)
{
	T *ptr = static_cast<T *>(GetHandle(handle, type));
	if (!ptr)
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid %s handle: %d", what, handle);
	return ptr;
}

SQL_Connection *LookupTuple(AMX *amx, cell handle)
{
	return Lookup<SQL_Connection>(amx, handle, Handle_Connection, "info tuple");
}

IDatabase *LookupDatabase(AMX *amx, cell handle)
{
	return Lookup<IDatabase>(amx, handle, Handle_Database, "database");
}

AmxQueryInfo *LookupQuery(AMX *amx, cell handle)
{
	return Lookup<AmxQueryInfo>(amx, handle, Handle_Query, "query");
}

IResultSet *LookupResult(AMX *amx, cell handle, bool needRow)
{
	AmxQueryInfo *query = LookupQuery(amx, handle);
	if (!query)
		return nullptr;

	IResultSet *rs = query->info.rs;
	if (!rs || (needRow && rs->IsDone())) {
		MF_LogError(amx, AMX_ERR_NATIVE, "No result set in this query!");
		return nullptr;
	}
	return rs;
}

bool ValidColumn(AMX *amx, IResultSet *rs, cell column)
{
	if (static_cast<unsigned int>(column) < rs->FieldCount())
		return true;
	MF_LogError(amx, AMX_ERR_NATIVE, "Invalid column: %d", column);
	return false;
}

cell AMX_NATIVE_CALL SQL_MakeDbTuple(AMX *amx, cell *params)
{
	int len;
	SQL_Connection *sql = new SQL_Connection;
	SplitHostPort(MF_GetAmxString(amx, params[1], 0, &len), sql->host, sql->port);
	sql->user = MF_GetAmxString(amx, params[2], 0, &len);
	sql->pass = MF_GetAmxString(amx, params[3], 0, &len);
	sql->db = MF_GetAmxString(amx, params[4], 0, &len);
	if (params[0] / sizeof(cell) >= 5 && params[5] > 0)
		sql->max_timeout = static_cast<unsigned int>(params[5]);

	return MakeHandle(sql, Handle_Connection, FreeConnection);
}

cell AMX_NATIVE_CALL SQL_FreeHandle(AMX *amx, cell *params)
{
	if (!FreeHandle(params[1])) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid handle: %d", params[1]);
		return 0;
	}
	return 1;
}

cell AMX_NATIVE_CALL SQL_Connect(AMX *amx, cell *params)
{
	SQL_Connection *sql = LookupTuple(amx, params[1]);
	if (!sql)
		return 0;

	DatabaseInfo info;
	info.host = sql->host.c_str();
	info.user = sql->user.c_str();
	info.pass = sql->pass.c_str();
	info.database = sql->db.c_str();
	info.charset = sql->charset.c_str();
	info.port = sql->port;
	info.max_timeout = sql->max_timeout;

	char error[512] = "";
	int errcode = 0;
	IDatabase *db = ConnectPlugin(info, &errcode, error, sizeof(error));
	if (!db) {
		*MF_GetAmxAddr(amx, params[2]) = errcode;
		SetText(amx, params[3], error, params[4]);
		return 0;
	}

	return MakeHandle(db, Handle_Database, FreeDatabase);
}

cell AMX_NATIVE_CALL SQL_PrepareQuery(AMX *amx, cell *params)
{
	IDatabase *db = LookupDatabase(amx, params[1]);
	if (!db)
		return 0;

	std::string text;
	if (!FormatQuery(amx, params, 2, text))
		return 0;

	AmxQueryInfo *query = new AmxQueryInfo;
	query->pQuery = db->PrepareQuery(text.c_str());
	return MakeHandle(query, Handle_Query, FreeQuery);
}

cell AMX_NATIVE_CALL SQL_Execute(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	if (!query)
		return 0;

	if (!query->pQuery) {
		MF_LogError(amx, AMX_ERR_NATIVE, "A threaded query can not be executed again");
		return 0;
	}

	query->error[0] = '\0';
	return query->pQuery->Execute2(&query->info, query->error, sizeof(query->error));
}

cell AMX_NATIVE_CALL SQL_QueryError(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	if (!query)
		return 0;

	SetText(amx, params[2], query->error, params[3]);
	return query->info.errorcode;
}

cell AMX_NATIVE_CALL SQL_MoreResults(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	return query && query->info.rs && !query->info.rs->IsDone();
}

cell AMX_NATIVE_CALL SQL_IsNull(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], true);
	return rs && ValidColumn(amx, rs, params[2]) && rs->GetRow()->IsNull(params[2]);
}

cell AMX_NATIVE_CALL SQL_ReadResult(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], true);
	if (!rs || !ValidColumn(amx, rs, params[2]))
		return 0;

	IResultRow *row = rs->GetRow();
	switch (params[0] / sizeof(cell)) {
		case 2:
			return row->GetInt(params[2]);
		case 3: {
			REAL value = row->GetFloat(params[2]);
			*MF_GetAmxAddr(amx, params[3]) = amx_ftoc(value);
			return 1;
		}
		case 4: {
			const char *value = row->GetString(params[2]);
			SetText(amx, params[3], value ? value : "", *MF_GetAmxAddr(amx, params[4]));
			return 1;
		}
	}

	MF_LogError(amx, AMX_ERR_NATIVE, "Bad number of arguments passed.");
	return 0;
}

cell AMX_NATIVE_CALL SQL_NextRow(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], true);
	if (!rs)
		return 0;

	rs->NextRow();
	return 1;
}

cell AMX_NATIVE_CALL SQL_AffectedRows(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	return query ? static_cast<cell>(query->info.affected_rows) : 0;
}

cell AMX_NATIVE_CALL SQL_NumResults(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	return query && query->info.rs ? query->info.rs->RowCount() : 0;
}

cell AMX_NATIVE_CALL SQL_NumColumns(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], false);
	return rs ? rs->FieldCount() : 0;
}

cell AMX_NATIVE_CALL SQL_FieldNumToName(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], false);
	if (!rs || !ValidColumn(amx, rs, params[2]))
		return 0;

	SetText(amx, params[3], rs->FieldNumToName(params[2]), params[4]);
	return 1;
}

cell AMX_NATIVE_CALL SQL_FieldNameToNum(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], false);
	if (!rs)
		return 0;

	int len;
	unsigned int column;
	return rs->FieldNameToNum(MF_GetAmxString(amx, params[2], 0, &len), &column) ? static_cast<cell>(column) : -1;
}

cell AMX_NATIVE_CALL SQL_GetQueryString(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	if (!query)
		return 0;

	return SetText(amx, params[2], query->pQuery ? query->pQuery->GetQueryString() : query->opt_ptr, params[3]);
}

cell AMX_NATIVE_CALL SQL_GetInsertId(AMX *amx, cell *params)
{
	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	return query ? static_cast<cell>(query->info.insert_id) : 0;
}

cell AMX_NATIVE_CALL SQL_GetAffinity(AMX *amx, cell *params)
{
	return SetText(amx, params[1], g_Mysql.NameString(), params[2]);
}

cell AMX_NATIVE_CALL SQL_SetAffinity(AMX *amx, cell *params)
{
	int len;
	const char *name = MF_GetAmxString(amx, params[1], 0, &len);
	if (!*name || !strcasecmp(name, g_Mysql.NameString()))
		return 1;

	for (SqlFunctions *funcs = static_cast<SqlFunctions *>(MF_RequestFunction(SQL_DRIVER_FUNC)); funcs; funcs = funcs->prev) {
		if (funcs->driver->IsCompatDriver(name))
			return funcs->set_affinity(amx);
	}
	return 0;
}

cell AMX_NATIVE_CALL SQL_Rewind(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], false);
	if (!rs)
		return 0;

	rs->Rewind();
	return 1;
}

cell AMX_NATIVE_CALL SQL_NextResultSet(AMX *amx, cell *params)
{
	IResultSet *rs = LookupResult(amx, params[1], false);
	if (!rs)
		return 0;

	if (rs->NextResultSet())
		return 1;

	AmxQueryInfo *query = LookupQuery(amx, params[1]);
	const MysqlResultSet *result = static_cast<MysqlResultSet *>(rs);
	if (result->ErrorCode())
		SetError(result->ErrorCode(), result->ErrorText(), &query->info.errorcode, query->error, sizeof(query->error));
	query->info.rs = nullptr;
	return 0;
}

cell Quote(AMX *amx, cell *params, std::string str)
{
	IDatabase *db = nullptr;
	if (params[1] && !(db = LookupDatabase(amx, params[1])))
		return 0;
	if (params[3] < 0)
		return -1;

	size_t max = static_cast<size_t>(params[3]);
	std::vector<char> buffer;
	while (true) {
		size_t size;
		buffer.resize(str.size() * 2 + 1);
		int needed = db ? db->QuoteString(str.c_str(), buffer.data(), buffer.size(), &size)
			: g_Mysql.QuoteString(str.c_str(), buffer.data(), buffer.size(), &size);
		if (needed)
			return -1;
		if (size <= max)
			return MF_SetAmxString(amx, params[2], buffer.data(), params[3]);
		str.resize(CutText(str.c_str(), str.size(), str.size() - (size - max + 1) / 2));
	}
}

cell AMX_NATIVE_CALL SQL_QuoteString(AMX *amx, cell *params)
{
	return Quote(amx, params, ReadText(amx, params[4]));
}

cell AMX_NATIVE_CALL SQL_QuoteStringFmt(AMX *amx, cell *params)
{
	std::string text;
	return FormatText(amx, params, 4, text) ? Quote(amx, params, text) : -1;
}

cell AMX_NATIVE_CALL SQL_SetCharset(AMX *amx, cell *params)
{
	int len;
	const char *charset = MF_GetAmxString(amx, params[2], 0, &len);

	if (SQL_Connection *sql = static_cast<SQL_Connection *>(GetHandle(params[1], Handle_Connection))) {
		if (!mariadb_get_charset_by_name(charset))
			return 0;
		sql->charset = charset;
		return 1;
	}

	IDatabase *db = Lookup<IDatabase>(amx, params[1], Handle_Database, "info tuple or database");
	return db && db->SetCharacterSet(charset);
}

}

AMX_NATIVE_INFO g_BaseSqlNatives[] = {
	{ "SQL_MakeDbTuple",    Checked<SQL_MakeDbTuple, 4> },
	{ "SQL_FreeHandle",     Checked<SQL_FreeHandle, 1> },
	{ "SQL_Connect",        Checked<SQL_Connect, 4> },
	{ "SQL_PrepareQuery",   Checked<SQL_PrepareQuery, 2> },
	{ "SQL_Execute",        Checked<SQL_Execute, 1> },
	{ "SQL_QueryError",     Checked<SQL_QueryError, 3> },
	{ "SQL_MoreResults",    Checked<SQL_MoreResults, 1> },
	{ "SQL_IsNull",         Checked<SQL_IsNull, 2> },
	{ "SQL_ReadResult",     Checked<SQL_ReadResult, 2> },
	{ "SQL_NextRow",        Checked<SQL_NextRow, 1> },
	{ "SQL_AffectedRows",   Checked<SQL_AffectedRows, 1> },
	{ "SQL_NumResults",     Checked<SQL_NumResults, 1> },
	{ "SQL_NumColumns",     Checked<SQL_NumColumns, 1> },
	{ "SQL_FieldNumToName", Checked<SQL_FieldNumToName, 4> },
	{ "SQL_FieldNameToNum", Checked<SQL_FieldNameToNum, 2> },
	{ "SQL_GetAffinity",    Checked<SQL_GetAffinity, 2> },
	{ "SQL_SetAffinity",    Checked<SQL_SetAffinity, 1> },
	{ "SQL_GetInsertId",    Checked<SQL_GetInsertId, 1> },
	{ "SQL_GetQueryString", Checked<SQL_GetQueryString, 3> },
	{ "SQL_Rewind",         Checked<SQL_Rewind, 1> },
	{ "SQL_QuoteString",    Checked<SQL_QuoteString, 4> },
	{ "SQL_QuoteStringFmt", Checked<SQL_QuoteStringFmt, 4> },
	{ "SQL_NextResultSet",  Checked<SQL_NextResultSet, 1> },
	{ "SQL_SetCharset",     Checked<SQL_SetCharset, 2> },
	{ nullptr, nullptr },
};
