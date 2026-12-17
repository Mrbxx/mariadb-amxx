// vim: set ts=4 sw=4 tw=99 noet:
//
// AMX Mod X, based on AMX Mod by Aleksander Naszko ("OLO").
// Copyright (C) The AMX Mod X Development Team.
//
// This software is licensed under the GNU General Public License, version 3 or higher.
// Additional exceptions apply. For full license details, see LICENSE.txt or visit:
//     https://alliedmods.net/amxmodx-license

#include "worker.h"
#include "module.h"
#include "pool.h"

#include <errmsg.h>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

using namespace SourceMod;

typedef std::chrono::steady_clock Clock;

static const cell ReservedCells = 512;
static const int FinishRounds = 8;

static bool IsNetworkError(int code)
{
	return code == CR_CONNECTION_ERROR || code == CR_CONN_HOST_ERROR || code == CR_UNKNOWN_HOST
		|| code == CR_SERVER_GONE_ERROR || code == CR_SERVER_LOST;
}

struct Failure {
	std::string host;
	unsigned int port;
	int code;
	std::string error;
};

class QueryJob {
public:
	QueryJob(const SQL_Connection &target, std::string query, int forward) :
		m_Target(target), m_Settings(ReadSettings()), m_Query(std::move(query)), m_Forward(forward), m_QueueTime(gpGlobals->time)
	{
	}

	~QueryJob()
	{
		MF_UnregisterSPForward(m_Forward);
	}

	QueryJob(const QueryJob &) = delete;
	QueryJob &operator=(const QueryJob &) = delete;

	void SetData(const cell *data, size_t len)
	{
		m_Data.assign(data, data + len);
	}

	bool Run(SessionPool &pool)
	{
		MysqlDatabase *db = pool.Acquire(m_Target, m_Settings, &m_Info.info.errorcode, m_Info.error, sizeof(m_Info.error));
		if (!db)
			return false;

		m_Connected = true;
		MysqlQuery *query = new MysqlQuery(m_Query.c_str(), db);
		m_Succeeded = query->Execute2(&m_Info.info, m_Info.error, sizeof(m_Info.error))
			&& query->Finish(&m_Info.info, m_Info.error, sizeof(m_Info.error));
		m_Result.reset(query->TakeResult());
		query->FreeHandle();
		return m_Succeeded || m_Info.info.errorcode < CR_MIN_ERROR || m_Info.info.errorcode > CR_MAX_ERROR;
	}

	bool FindFailure(std::vector<Failure> &failures)
	{
		for (const Failure &f : failures) {
			if (f.host == m_Target.host && f.port == m_Target.port) {
				Fail(f.code, f.error.c_str());
				return true;
			}
		}
		return false;
	}

	void RecordFailure(std::vector<Failure> &failures) const
	{
		if (!m_Connected && IsNetworkError(m_Info.info.errorcode))
			failures.push_back({ m_Target.host, m_Target.port, m_Info.info.errorcode, m_Info.error });
	}

	bool Expire(Clock::time_point start)
	{
		unsigned int timeout = m_Target.max_timeout ? m_Target.max_timeout : m_Settings.timeout;
		if (Clock::now() - start < std::chrono::seconds(timeout))
			return false;
		Fail(CR_SERVER_LOST, "The query was not sent, the map change ran out of time");
		return true;
	}

	void Callback()
	{
		cell empty[1] = { 0 };
		cell data = m_Data.empty() ? MF_PrepareCellArray(empty, 1)
			: MF_PrepareCellArray(m_Data.data(), static_cast<unsigned int>(m_Data.size()));
		int state = !m_Connected ? -2 : !m_Succeeded ? -1 : 0;
		float elapsed = gpGlobals->time - m_QueueTime;

		m_Info.opt_ptr = m_Query.c_str();
		unsigned int handle = MakeHandle(&m_Info, Handle_Query, nullptr);
		MF_ExecuteForward(m_Forward,
			static_cast<cell>(state),
			static_cast<cell>(handle),
			state ? m_Info.error : "",
			static_cast<cell>(state ? m_Info.info.errorcode : 0),
			data,
			static_cast<cell>(m_Data.size()),
			amx_ftoc(elapsed));

		if (GetHandle(handle, Handle_Query) == &m_Info)
			FreeHandle(handle);
	}

private:
	void Fail(int code, const char *text)
	{
		SetError(code, text, &m_Info.info.errorcode, m_Info.error, sizeof(m_Info.error));
	}

	SQL_Connection m_Target;
	Settings m_Settings;
	std::string m_Query;
	std::vector<cell> m_Data;
	int m_Forward;
	float m_QueueTime;
	bool m_Connected = false;
	bool m_Succeeded = false;
	AmxQueryInfo m_Info;
	std::unique_ptr<MysqlResultSet> m_Result;
};

typedef std::deque<std::unique_ptr<QueryJob>> JobQueue;

static std::mutex &g_Lock = *new std::mutex;
static std::condition_variable &g_Wake = *new std::condition_variable;
static std::condition_variable &g_Dropped = *new std::condition_variable;
static JobQueue &g_Pending = *new JobQueue;
static JobQueue &g_Done = *new JobQueue;
static bool g_Stopping = false;
static bool g_DropSessions = false;
static bool g_HadSessions = false;
static Clock::time_point g_StopTime;
static std::thread *g_Thread = nullptr;
static bool g_Finishing = false;

static void ProcessQueue()
{
	SessionPool pool;
	std::vector<Failure> failures;
	std::unique_lock<std::mutex> lock(g_Lock);

	while (true) {
		auto ready = [] { return g_Stopping || g_DropSessions || !g_Pending.empty(); };
		if (pool.Empty()) {
			g_Wake.wait(lock, ready);
		} else if (!g_Wake.wait_until(lock, std::chrono::system_clock::now() + (pool.NextExpiry() - Clock::now()), ready)) {
			lock.unlock();
			pool.CloseIdle();
			lock.lock();
			continue;
		}
		if (g_DropSessions) {
			lock.unlock();
			bool closed = pool.CloseAll();
			lock.lock();
			g_HadSessions = closed;
			g_DropSessions = false;
			g_Dropped.notify_one();
			continue;
		}
		if (g_Pending.empty())
			break;

		std::unique_ptr<QueryJob> job = std::move(g_Pending.front());
		g_Pending.pop_front();

		bool healthy = false;
		if (!g_Stopping || (!job->FindFailure(failures) && !job->Expire(g_StopTime))) {
			lock.unlock();
			healthy = job->Run(pool);
			lock.lock();
			if (g_Stopping)
				job->RecordFailure(failures);
		}
		g_Done.push_back(std::move(job));
		if (g_Stopping && g_Pending.empty())
			break;

		lock.unlock();
		if (healthy)
			pool.Recycle();
		else
			pool.Discard();
		lock.lock();
	}
}

static void StartThread()
{
	sigset_t all, previous;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &previous);
	try {
		g_Thread = new std::thread(ProcessQueue);
	} catch (const std::system_error &e) {
		g_Thread = nullptr;
		MF_Log("Unable to start the query thread: %s", e.what());
	}
	pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}

void WorkerStart()
{
	if (g_Thread)
		return;

	g_Stopping = false;
	g_DropSessions = false;
	StartThread();
}

static void Join()
{
	if (!g_Thread)
		return;

	{
		std::lock_guard<std::mutex> lock(g_Lock);
		if (!g_Stopping)
			g_StopTime = Clock::now();
		g_Stopping = true;
	}
	g_Wake.notify_one();
	g_Thread->join();
	delete g_Thread;
	g_Thread = nullptr;
}

bool WorkerDropSessions()
{
	if (!g_Thread)
		return false;

	std::unique_lock<std::mutex> lock(g_Lock);
	g_HadSessions = false;
	g_DropSessions = true;
	g_Wake.notify_one();
	g_Dropped.wait_until(lock, std::chrono::system_clock::now() + std::chrono::milliseconds(250), [] { return !g_DropSessions; });
	return g_HadSessions;
}

void WorkerRunCallbacks()
{
	size_t count;
	{
		std::lock_guard<std::mutex> lock(g_Lock);
		count = g_Done.size();
	}

	while (count--) {
		std::unique_ptr<QueryJob> job;
		{
			std::lock_guard<std::mutex> lock(g_Lock);
			if (g_Done.empty())
				return;
			job = std::move(g_Done.front());
			g_Done.pop_front();
		}
		job->Callback();
	}
}

void WorkerFinish()
{
	if (!g_Thread)
		return;

	for (int round = 1; g_Thread; round++) {
		Join();
		g_Finishing = round < FinishRounds;
		WorkerRunCallbacks();
		if (!g_Pending.empty())
			StartThread();
	}
	g_Finishing = false;
	g_Pending.clear();
}

void WorkerCancel()
{
	JobQueue dropped;
	{
		std::lock_guard<std::mutex> lock(g_Lock);
		dropped.swap(g_Pending);
	}
	dropped.clear();
	Join();
	g_Done.clear();
}

static cell AMX_NATIVE_CALL SQL_ThreadQuery(AMX *amx, cell *params)
{
	if (!g_Thread && !g_Finishing) {
		MF_LogError(amx, AMX_ERR_NATIVE, "The query thread is not running");
		return 0;
	}

	SQL_Connection *cn = static_cast<SQL_Connection *>(GetHandle(params[1], Handle_Connection));
	if (!cn) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid info tuple handle: %d", params[1]);
		return 0;
	}

	if (params[5] < 0) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Invalid data size: %d", params[5]);
		return 0;
	}

	cell room = (amx->stp - amx->hlw) / static_cast<cell>(sizeof(cell)) - ReservedCells;
	if (params[5] > 0 && params[5] > room) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Data of %d cells does not fit in the plugin, the limit is %d. Raise it with #pragma dynamic", params[5], room);
		return 0;
	}

	int len;
	const char *handler = MF_GetAmxString(amx, params[2], 0, &len);
	int fwd = MF_RegisterSPForwardByName(amx, handler, FP_CELL, FP_CELL, FP_STRING, FP_CELL, FP_ARRAY, FP_CELL, FP_CELL, FP_DONE);
	if (fwd < 1) {
		MF_LogError(amx, AMX_ERR_NATIVE, "Function not found: %s", handler);
		return 0;
	}

	std::unique_ptr<QueryJob> job(new QueryJob(*cn, ReadText(amx, params[3]), fwd));
	if (params[5] > 0)
		job->SetData(MF_GetAmxAddr(amx, params[4]), static_cast<size_t>(params[5]));

	{
		std::lock_guard<std::mutex> lock(g_Lock);
		g_Pending.push_back(std::move(job));
	}
	g_Wake.notify_one();

	return 1;
}

AMX_NATIVE_INFO g_ThreadSqlNatives[] = {
	{ "SQL_ThreadQuery", Checked<SQL_ThreadQuery, 5> },
	{ nullptr, nullptr },
};
