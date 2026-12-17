// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "pool.h"

#include <mysqld_error.h>
#include <unistd.h>

using namespace SourceMod;

static const size_t MaxSessions = 8;
static const std::chrono::seconds IdleLimit(5);
static const std::chrono::seconds PingAfter(1);

static DatabaseInfo Describe(const SQL_Connection &target)
{
	DatabaseInfo info;
	info.host = target.host.c_str();
	info.user = target.user.c_str();
	info.pass = target.pass.c_str();
	info.database = target.db.c_str();
	info.charset = target.charset.c_str();
	info.port = target.port;
	return info;
}

static bool Same(const SQL_Connection &a, const SQL_Connection &b)
{
	return a.host == b.host && a.port == b.port && a.user == b.user && a.pass == b.pass && a.db == b.db
		&& a.charset == b.charset && a.max_timeout == b.max_timeout;
}

static bool Same(const Settings &a, const Settings &b)
{
	return a.timeout == b.timeout && a.tls == b.tls && a.tlsCa == b.tlsCa && a.charset == b.charset;
}

bool IsLimitError(int code)
{
	return code == ER_CON_COUNT_ERROR || code == ER_TOO_MANY_USER_CONNECTIONS || code == ER_USER_LIMIT_REACHED;
}

SessionPool::~SessionPool()
{
	CloseAll();
}

bool SessionPool::CloseAll()
{
	bool closed = !m_Sessions.empty();
	for (Session &s : m_Sessions)
		s.db->FreeHandle();
	m_Sessions.clear();
	return closed;
}

MysqlDatabase *SessionPool::Acquire(const SQL_Connection &target, const Settings &settings, int *errcode, char *error, size_t maxlength)
{
	for (auto it = m_Sessions.begin(); it != m_Sessions.end(); ++it) {
		if (!Same(it->target, target) || !Same(it->settings, settings))
			continue;

		if (it->db->IsAlive(Clock::now() - it->used >= PingAfter)) {
			m_Sessions.splice(m_Sessions.begin(), m_Sessions, it);
			m_Active = true;
			return it->db;
		}

		it->db->FreeHandle();
		m_Sessions.erase(it);
		break;
	}

	int code = 0;
	MysqlDatabase *db = g_Mysql.Open(Describe(target), settings, target.max_timeout, &code, error, maxlength);
	if (!db && IsLimitError(code) && CloseAll()) {
		for (int i = 0; i < 10 && !db && IsLimitError(code); i++) {
			usleep(20000);
			db = g_Mysql.Open(Describe(target), settings, target.max_timeout, &code, error, maxlength);
		}
	}
	*errcode = code;
	if (!db)
		return nullptr;

	db->DisableReconnect();
	m_Sessions.push_front({ target, settings, db, Clock::now(), false });
	m_Active = true;
	if (m_Sessions.size() > MaxSessions) {
		m_Sessions.back().db->FreeHandle();
		m_Sessions.pop_back();
	}
	return db;
}

void SessionPool::Discard()
{
	if (!m_Active)
		return;

	m_Sessions.front().db->FreeHandle();
	m_Sessions.pop_front();
	m_Active = false;
}

void SessionPool::Recycle()
{
	if (!m_Active)
		return;

	Session &s = m_Sessions.front();
	if (!s.db->Reset(Describe(s.target)) || (!s.checked && !s.db->IsReusable())) {
		Discard();
		return;
	}
	s.checked = true;
	s.used = Clock::now();
	m_Active = false;
}

void SessionPool::CloseIdle()
{
	while (!m_Sessions.empty() && Clock::now() - m_Sessions.back().used >= IdleLimit) {
		m_Sessions.back().db->FreeHandle();
		m_Sessions.pop_back();
	}
}

SessionPool::Clock::time_point SessionPool::NextExpiry() const
{
	return m_Sessions.back().used + IdleLimit;
}
