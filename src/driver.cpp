// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "driver.h"

#include <errmsg.h>
extern "C" {
#include <ma_pvio.h>
}
#include <poll.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <vector>

using namespace SourceMod;

MysqlDriver g_Mysql;

static const unsigned int PingTimeout = 2;

void SetError(int code, const char *text, int *errcode, char *error, size_t maxlength)
{
	if (errcode)
		*errcode = code;
	if (error && maxlength)
		snprintf(error, maxlength, "%s", text);
}

int ToInt(const char *text)
{
	long long value = strtoll(text, nullptr, 10);
	if (value > UINT_MAX)
		return INT_MAX;
	if (value < INT_MIN)
		return INT_MIN;
	return static_cast<int>(static_cast<unsigned int>(value));
}

MysqlResultSet::MysqlResultSet(MYSQL_RES *res, MysqlDatabase *db, unsigned int serial) :
	m_Db(db), m_Serial(serial)
{
	m_Db->AddRef();
	Load(res);
}

MysqlResultSet::~MysqlResultSet()
{
	mysql_free_result(m_Res);
	if (m_Db && m_Db->IsCurrent(m_Serial))
		m_Db->Drain();
	Detach();
}

void MysqlResultSet::Load(MYSQL_RES *res)
{
	mysql_free_result(m_Res);
	m_Res = res;
	m_Row = nullptr;
	m_Rows = res ? static_cast<unsigned int>(mysql_num_rows(res)) : 0;
	m_Columns = res ? mysql_num_fields(res) : 0;
	if (m_Rows > 0)
		NextRow();
}

void MysqlResultSet::Detach()
{
	if (m_Db)
		m_Db->Release();
	m_Db = nullptr;
}

void MysqlResultSet::FreeHandle()
{
	delete this;
}

unsigned int MysqlResultSet::RowCount()
{
	return m_Rows;
}

unsigned int MysqlResultSet::FieldCount()
{
	return m_Columns;
}

const char *MysqlResultSet::FieldNumToName(unsigned int num)
{
	if (num >= m_Columns)
		return nullptr;

	MYSQL_FIELD *field = mysql_fetch_field_direct(m_Res, num);
	return field && field->name ? field->name : "";
}

bool MysqlResultSet::FieldNameToNum(const char *name, unsigned int *columnId)
{
	for (unsigned int i = 0; i < m_Columns; i++) {
		if (strcmp(name, FieldNumToName(i)) == 0) {
			if (columnId)
				*columnId = i;
			return true;
		}
	}

	return false;
}

bool MysqlResultSet::IsDone()
{
	return m_Row == nullptr;
}

IResultRow *MysqlResultSet::GetRow()
{
	return this;
}

void MysqlResultSet::NextRow()
{
	m_Row = m_Res ? mysql_fetch_row(m_Res) : nullptr;
}

void MysqlResultSet::Rewind()
{
	if (!m_Res)
		return;

	mysql_data_seek(m_Res, 0);
	NextRow();
}

bool MysqlResultSet::NextResultSet()
{
	if (!m_Db || !m_Db->IsCurrent(m_Serial) || !mysql_more_results(m_Db->Raw()))
		return false;

	MYSQL *mysql = m_Db->Raw();
	MYSQL_RES *res = nullptr;
	bool ok = mysql_next_result(mysql) == 0;
	if (ok) {
		res = mysql_store_result(mysql);
		ok = res || mysql_field_count(mysql) == 0;
	}
	if (!ok) {
		m_ErrorCode = static_cast<int>(mysql_errno(mysql));
		m_Error = mysql_error(mysql);
	}

	Load(res);
	return res != nullptr;
}

const char *MysqlResultSet::GetString(unsigned int columnId)
{
	return m_Row && columnId < m_Columns ? m_Row[columnId] : nullptr;
}

const char *MysqlResultSet::Text(unsigned int columnId)
{
	const char *value = GetString(columnId);
	return value ? value : "";
}

double MysqlResultSet::GetDouble(unsigned int columnId)
{
	return atof(Text(columnId));
}

float MysqlResultSet::GetFloat(unsigned int columnId)
{
	return static_cast<float>(atof(Text(columnId)));
}

int MysqlResultSet::GetInt(unsigned int columnId)
{
	return ToInt(Text(columnId));
}

bool MysqlResultSet::IsNull(unsigned int columnId)
{
	return GetString(columnId) == nullptr;
}

const char *MysqlResultSet::GetRaw(unsigned int columnId, size_t *length)
{
	const char *value = GetString(columnId);
	if (length)
		*length = value ? mysql_fetch_lengths(m_Res)[columnId] : 0;
	return value;
}

MysqlQuery::MysqlQuery(const char *query, MysqlDatabase *db) :
	m_Db(db), m_Query(query)
{
	m_Db->AddRef();
}

MysqlQuery::~MysqlQuery()
{
	FreeResult();
	if (m_Owned && m_Db->IsCurrent(m_Owned))
		m_Db->Drain();
	m_Db->Release();
}

void MysqlQuery::FreeHandle()
{
	delete this;
}

void MysqlQuery::FreeResult()
{
	delete m_Result;
	m_Result = nullptr;
}

MysqlResultSet *MysqlQuery::TakeResult()
{
	MysqlResultSet *result = m_Result;
	m_Result = nullptr;
	if (result)
		result->Detach();
	return result;
}

bool MysqlQuery::Finish(QueryInfo *info, char *error, size_t maxlength)
{
	if (m_Db->Drain(&info->errorcode, error, maxlength))
		return true;

	info->success = false;
	info->rs = nullptr;
	return false;
}

const char *MysqlQuery::GetQueryString()
{
	return m_Query.c_str();
}

bool MysqlQuery::ExecuteR(QueryInfo *info, char *error, size_t maxlength)
{
	MYSQL *mysql = m_Db->Raw();

	memset(info, 0, sizeof(*info));
	if (!mysql) {
		SetError(CR_SERVER_GONE_ERROR, "The database handle of this query was freed", &info->errorcode, error, maxlength);
		return false;
	}
	m_Serial = m_Db->BeginQuery();

	MYSQL_RES *res = nullptr;
	bool ok = mysql_real_query(mysql, m_Query.data(), static_cast<unsigned long>(m_Query.size())) == 0;
	if (ok) {
		res = mysql_store_result(mysql);
		ok = res || mysql_field_count(mysql) == 0;
	}

	if (!ok) {
		SetError(static_cast<int>(mysql_errno(mysql)), mysql_error(mysql), &info->errorcode, error, maxlength);
		return false;
	}

	info->success = true;
	info->affected_rows = mysql_affected_rows(mysql);
	info->insert_id = mysql_insert_id(mysql);
	if (res)
		info->rs = new MysqlResultSet(res, m_Db, m_Serial);

	return true;
}

bool MysqlQuery::Execute(QueryInfo *info, char *error, size_t maxlength)
{
	QueryInfo unused;
	if (!info)
		info = &unused;

	FreeResult();
	bool ok = ExecuteR(info, error, maxlength);
	m_Owned = m_Serial;
	m_Result = static_cast<MysqlResultSet *>(info->rs);
	return ok;
}

bool MysqlQuery::Execute2(QueryInfo *info, char *error, size_t maxlength)
{
	return Execute(info, error, maxlength);
}

MysqlDatabase::MysqlDatabase(MYSQL *mysql, ISQLDriver *driver) :
	m_Mysql(mysql), m_Driver(driver)
{
}

MysqlDatabase::~MysqlDatabase()
{
	Close();
}

void MysqlDatabase::Close()
{
	if (m_Mysql)
		mysql_close(m_Mysql);
	m_Mysql = nullptr;
	m_Serial = 0;
}

void MysqlDatabase::AddRef()
{
	m_Refs++;
}

void MysqlDatabase::Release()
{
	if (--m_Refs == 0)
		delete this;
}

void MysqlDatabase::FreeHandle()
{
	Drain();
	Close();
	Release();
}

ISQLDriver *MysqlDatabase::Driver()
{
	return m_Driver;
}

unsigned int MysqlDatabase::BeginQuery()
{
	Drain();
	if (++m_Serial == 0)
		m_Serial = 1;
	return m_Serial;
}

bool MysqlDatabase::Drain(int *errcode, char *error, size_t maxlength)
{
	while (m_Mysql && mysql_more_results(m_Mysql)) {
		MYSQL_RES *res = nullptr;
		bool ok = mysql_next_result(m_Mysql) == 0;
		if (ok) {
			res = mysql_store_result(m_Mysql);
			ok = res || mysql_field_count(m_Mysql) == 0;
		}
		mysql_free_result(res);
		if (!ok) {
			SetError(static_cast<int>(mysql_errno(m_Mysql)), mysql_error(m_Mysql), errcode, error, maxlength);
			return false;
		}
	}
	return true;
}

IQuery *MysqlDatabase::PrepareQuery(const char *query)
{
	return new MysqlQuery(query, this);
}

IQuery *MysqlDatabase::PrepareQueryFmt(const char *fmt, va_list ap)
{
	va_list copy;
	va_copy(copy, ap);
	int len = vsnprintf(nullptr, 0, fmt, copy);
	va_end(copy);

	std::vector<char> buffer(len > 0 ? len + 1 : 1);
	vsnprintf(buffer.data(), buffer.size(), fmt, ap);
	return PrepareQuery(buffer.data());
}

IQuery *MysqlDatabase::PrepareQueryFmt(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	IQuery *query = PrepareQueryFmt(fmt, ap);
	va_end(ap);
	return query;
}

int MysqlDatabase::QuoteString(const char *str, char buffer[], size_t maxlen, size_t *newsize)
{
	unsigned long size = static_cast<unsigned long>(strlen(str));
	unsigned long needed = size * 2 + 1;
	if (maxlen < needed)
		return static_cast<int>(needed);

	needed = mysql_real_escape_string(m_Mysql, buffer, str, size);
	if (newsize)
		*newsize = needed;
	return 0;
}

bool MysqlDatabase::SetCharacterSet(const char *characterset)
{
	Drain();
	return mysql_set_character_set(m_Mysql, characterset) == 0;
}

void MysqlDatabase::DisableReconnect()
{
	my_bool no = 0;
	mysql_options(m_Mysql, MYSQL_OPT_RECONNECT, &no);
}

bool MysqlDatabase::IsAlive(bool ping)
{
	pollfd fd = { static_cast<int>(mysql_get_socket(m_Mysql)), POLLIN, 0 };
	if (poll(&fd, 1, 0) != 0)
		return false;
	if (!ping)
		return true;

	unsigned int timeout = m_Mysql->options.read_timeout;
	SetReadTimeout(std::min(timeout, PingTimeout));
	bool alive = mysql_ping(m_Mysql) == 0;
	SetReadTimeout(timeout);
	return alive;
}

void MysqlDatabase::SetReadTimeout(unsigned int seconds)
{
	if (m_Mysql->net.pvio)
		ma_pvio_set_timeout(m_Mysql->net.pvio, PVIO_READ_TIMEOUT, static_cast<int>(seconds));
}

bool MysqlDatabase::Reset(const DatabaseInfo &info)
{
	Drain();
	unsigned int timeout = m_Mysql->options.read_timeout;
	SetReadTimeout(std::min(timeout, PingTimeout));
	if (mysql_change_user(m_Mysql, info.user, info.pass, info.database && *info.database ? info.database : nullptr))
		return false;
	SetReadTimeout(timeout);
	return !info.charset || !*info.charset || SetCharacterSet(info.charset);
}

bool MysqlDatabase::IsReusable()
{
	unsigned long version = mysql_get_server_version(m_Mysql);
	if (version < 50700 || (version >= 100000 && version < 100200))
		return false;

	static const char query[] = "SELECT @@global.init_connect";
	if (mysql_real_query(m_Mysql, query, sizeof(query) - 1))
		return false;

	MYSQL_RES *res = mysql_store_result(m_Mysql);
	MYSQL_ROW row = res ? mysql_fetch_row(res) : nullptr;
	bool reusable = row && (!row[0] || !*row[0]);
	mysql_free_result(res);
	return reusable;
}

static MYSQL *TryConnect(const DatabaseInfo &info, const Settings &settings, unsigned int timeout, TlsMode tls,
	int *errcode, char *error, size_t maxlength)
{
	MYSQL *mysql = mysql_init(nullptr);
	if (!mysql) {
		SetError(-1, "Initialization failed", errcode, error, maxlength);
		return nullptr;
	}

	my_bool yes = 1;
	my_bool verify = tls == TlsMode::Verify;
	unsigned int localInfile = 0;

	mysql_options(mysql, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
	mysql_options(mysql, MYSQL_OPT_READ_TIMEOUT, &timeout);
	mysql_options(mysql, MYSQL_OPT_WRITE_TIMEOUT, &timeout);
	mysql_options(mysql, MYSQL_OPT_RECONNECT, &yes);
	mysql_options(mysql, MYSQL_OPT_LOCAL_INFILE, &localInfile);
	mysql_options(mysql, MYSQL_SET_CHARSET_NAME, settings.charset.c_str());
	mysql_options(mysql, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &verify);
	if (tls != TlsMode::Off)
		mysql_options(mysql, MYSQL_OPT_SSL_ENFORCE, &yes);
	if (verify && !settings.tlsCa.empty())
		mysql_options(mysql, MYSQL_OPT_SSL_CA, settings.tlsCa.c_str());

	const char *database = info.database && *info.database ? info.database : nullptr;
	if (!mysql_real_connect(mysql, info.host, info.user, info.pass, database, info.port, nullptr, CLIENT_MULTI_STATEMENTS)) {
		SetError(static_cast<int>(mysql_errno(mysql)), mysql_error(mysql), errcode, error, maxlength);
		mysql_close(mysql);
		return nullptr;
	}

	return mysql;
}

static bool IsLocal(const char *host)
{
	return !host || !*host || !strcasecmp(host, "localhost") || !strcmp(host, "127.0.0.1") || !strcmp(host, "::1");
}

MysqlDatabase *MysqlDriver::Open(const DatabaseInfo &info, const Settings &settings, unsigned int timeout,
	int *errcode, char *error, size_t maxlength)
{
	if (settings.tls == TlsMode::Invalid) {
		SetError(-1, "Invalid mysql_tls in core.ini, expected off, auto or verify", errcode, error, maxlength);
		return nullptr;
	}

	if (!timeout)
		timeout = settings.timeout;

	TlsMode tls = settings.tls;
	if (tls == TlsMode::Auto && IsLocal(info.host))
		tls = TlsMode::Off;

	int code = 0;
	MYSQL *mysql = TryConnect(info, settings, timeout, tls, &code, error, maxlength);
	if (!mysql && tls == TlsMode::Auto && code == CR_SSL_CONNECTION_ERROR)
		mysql = TryConnect(info, settings, timeout, TlsMode::Off, &code, error, maxlength);

	if (!mysql) {
		if (errcode)
			*errcode = code;
		return nullptr;
	}

	MysqlDatabase *db = new MysqlDatabase(mysql, this);
	if (info.charset && *info.charset)
		db->SetCharacterSet(info.charset);
	return db;
}

IDatabase *MysqlDriver::Connect(DatabaseInfo *info, int *errcode, char *error, size_t maxlength)
{
	return Open(*info, ReadSettings(), 0, errcode, error, maxlength);
}

IDatabase *MysqlDriver::Connect2(DatabaseInfo *info, int *errcode, char *error, size_t maxlength)
{
	return Open(*info, ReadSettings(), info->max_timeout, errcode, error, maxlength);
}

const char *MysqlDriver::NameString()
{
	return "mysql";
}

bool MysqlDriver::IsCompatDriver(const char *namestring)
{
	return strncasecmp(namestring, "mysql", 5) == 0;
}

int MysqlDriver::QuoteString(const char *str, char buffer[], size_t maxlen, size_t *newsize)
{
	unsigned long size = static_cast<unsigned long>(strlen(str));
	unsigned long needed = size * 2 + 1;
	if (maxlen < needed)
		return static_cast<int>(needed);

	char *out = buffer;
	for (; *str; str++) {
		char escaped = 0;
		switch (*str) {
			case '\n': escaped = 'n'; break;
			case '\r': escaped = 'r'; break;
			case '\032': escaped = 'Z'; break;
			case '\\':
			case '\'':
			case '"': escaped = *str; break;
		}
		if (escaped)
			*out++ = '\\';
		*out++ = escaped ? escaped : *str;
	}
	*out = '\0';

	if (newsize)
		*newsize = static_cast<size_t>(out - buffer);
	return 0;
}
