// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#pragma once

#include "module.h"

#include <chrono>
#include <list>

bool IsLimitError(int code);

class SessionPool {
public:
	typedef std::chrono::steady_clock Clock;

	~SessionPool();

	MysqlDatabase *Acquire(const SQL_Connection &target, const Settings &settings, int *errcode, char *error, size_t maxlength);
	void Discard();
	void Recycle();
	void CloseIdle();
	bool CloseAll();
	bool Empty() const { return m_Sessions.empty(); }
	Clock::time_point NextExpiry() const;

private:
	struct Session {
		SQL_Connection target;
		Settings settings;
		MysqlDatabase *db;
		Clock::time_point used;
		bool checked;
	};

	std::list<Session> m_Sessions;
	bool m_Active = false;
};
