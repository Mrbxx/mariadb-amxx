// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#pragma once

#include "ISQLDriver.h"
#include "settings.h"

#include <mysql.h>

#include <cstddef>
#include <string>

class MysqlDatabase;

void SetError(int code, const char *text, int *errcode, char *error, size_t maxlength);
int ToInt(const char *text);

class MysqlResultSet final : public SourceMod::IResultSet, public SourceMod::IResultRow {
public:
	MysqlResultSet(MYSQL_RES *res, MysqlDatabase *db, unsigned int serial);
	~MysqlResultSet() override;
	void Detach();

	void FreeHandle() override;
	unsigned int RowCount() override;
	unsigned int FieldCount() override;
	const char *FieldNumToName(unsigned int num) override;
	bool FieldNameToNum(const char *name, unsigned int *columnId) override;
	bool IsDone() override;
	SourceMod::IResultRow *GetRow() override;
	void NextRow() override;
	void Rewind() override;
	bool NextResultSet() override;
	int ErrorCode() const { return m_ErrorCode; }
	const char *ErrorText() const { return m_Error.c_str(); }

	const char *GetString(unsigned int columnId) override;
	double GetDouble(unsigned int columnId) override;
	float GetFloat(unsigned int columnId) override;
	int GetInt(unsigned int columnId) override;
	bool IsNull(unsigned int columnId) override;
	const char *GetRaw(unsigned int columnId, size_t *length) override;

private:
	void Load(MYSQL_RES *res);
	const char *Text(unsigned int columnId);

	MYSQL_RES *m_Res = nullptr;
	MYSQL_ROW m_Row = nullptr;
	unsigned int m_Rows = 0;
	unsigned int m_Columns = 0;
	MysqlDatabase *m_Db;
	unsigned int m_Serial;
	int m_ErrorCode = 0;
	std::string m_Error;
};

class MysqlQuery final : public SourceMod::IQuery {
public:
	MysqlQuery(const char *query, MysqlDatabase *db);
	~MysqlQuery() override;

	void FreeHandle() override;
	bool Execute(SourceMod::QueryInfo *info, char *error, size_t maxlength) override;
	bool ExecuteR(SourceMod::QueryInfo *info, char *error, size_t maxlength) override;
	bool Execute2(SourceMod::QueryInfo *info, char *error, size_t maxlength) override;
	const char *GetQueryString() override;
	bool Finish(SourceMod::QueryInfo *info, char *error, size_t maxlength);
	MysqlResultSet *TakeResult();

private:
	void FreeResult();

	MysqlDatabase *m_Db;
	std::string m_Query;
	MysqlResultSet *m_Result = nullptr;
	unsigned int m_Serial = 0;
	unsigned int m_Owned = 0;
};

class MysqlDatabase final : public SourceMod::IDatabase {
public:
	MysqlDatabase(MYSQL *mysql, SourceMod::ISQLDriver *driver);

	void FreeHandle() override;
	SourceMod::ISQLDriver *Driver() override;
	SourceMod::IQuery *PrepareQueryFmt(const char *fmt, ...) override;
	SourceMod::IQuery *PrepareQueryFmt(const char *fmt, va_list ap) override;
	SourceMod::IQuery *PrepareQuery(const char *query) override;
	int QuoteString(const char *str, char buffer[], size_t maxlen, size_t *newsize) override;
	bool SetCharacterSet(const char *characterset) override;

	void AddRef();
	void Release();
	MYSQL *Raw() const { return m_Mysql; }
	unsigned int BeginQuery();
	bool IsCurrent(unsigned int serial) const { return serial == m_Serial; }
	bool Drain(int *errcode = nullptr, char *error = nullptr, size_t maxlength = 0);

	void DisableReconnect();
	bool IsAlive(bool ping);
	bool Reset(const SourceMod::DatabaseInfo &info);
	bool IsReusable();

private:
	~MysqlDatabase() override;
	void Close();
	void SetReadTimeout(unsigned int seconds);

	MYSQL *m_Mysql;
	SourceMod::ISQLDriver *m_Driver;
	unsigned int m_Refs = 1;
	unsigned int m_Serial = 0;
};

class MysqlDriver final : public SourceMod::ISQLDriver {
public:
	SourceMod::IDatabase *Connect(SourceMod::DatabaseInfo *info, int *errcode, char *error, size_t maxlength) override;
	SourceMod::IDatabase *Connect2(SourceMod::DatabaseInfo *info, int *errcode, char *error, size_t maxlength) override;
	const char *NameString() override;
	bool IsCompatDriver(const char *namestring) override;

	int QuoteString(const char *str, char buffer[], size_t maxlen, size_t *newsize);
	MysqlDatabase *Open(const SourceMod::DatabaseInfo &info, const Settings &settings, unsigned int timeout,
		int *errcode, char *error, size_t maxlength);
};

extern MysqlDriver g_Mysql;
