#include "amx_mock.h"
#include "sqlheaders.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <malloc.h>
#include <netinet/in.h>
#include <poll.h>
#include <resolv.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>

static std::string g_host, g_user, g_password, g_name;

static std::string Env(const char *name)
{
	const char *value = getenv(name);
	return value ? value : "";
}

static cell Tuple(const std::string &host, const std::string &user, const std::string &pass, int timeout = 5)
{
	return Invoke("SQL_MakeDbTuple", {host, user, pass, g_name, timeout}).ret;
}

static cell Tuple() { return Tuple(g_host, g_user, g_password); }

static cell Connect(cell tuple, std::string *error = nullptr, int *code = nullptr)
{
	Call c = Invoke("SQL_Connect", {tuple, B(1), B(512), 511});
	if (error) *error = c.out(1);
	if (code) *code = c.num(0);
	return c.ret;
}

static cell Open()
{
	cell tuple = Tuple(), db = Connect(tuple, &g_lastError);
	Invoke("SQL_FreeHandle", {tuple});
	return db;
}

static void Free(cell handle) { Invoke("SQL_FreeHandle", {handle}); }
static cell Prepare(cell db, const std::string &query) { return Invoke("SQL_PrepareQuery", {db, query}).ret; }
static cell Execute(cell query) { return Invoke("SQL_Execute", {query}).ret; }
static cell ReadInt(cell query, int column) { return Invoke("SQL_ReadResult", {query, column}).ret; }
static std::string ReadStr(cell query, int column, int max = 255) { return Invoke("SQL_ReadResult", {query, column, B(max + 1), Arg::raw({max})}).out(0); }

static std::string QueryError(cell query, int *code = nullptr)
{
	Call c = Invoke("SQL_QueryError", {query, B(256), 255});
	if (code) *code = c.ret;
	return c.out(0);
}

static bool Run(cell db, const std::string &query)
{
	cell q = Prepare(db, query);
	bool ok = Execute(q) == 1;
	if (!ok) g_lastError = QueryError(q);
	Free(q);
	return ok;
}

static std::string One(cell db, const std::string &query)
{
	cell q = Prepare(db, query);
	std::string r = Execute(q) && Invoke("SQL_MoreResults", {q}).ret ? ReadStr(q, 0) : "<" + QueryError(q) + ">";
	Free(q);
	return r;
}

static cell ThreadQuery(cell tuple, const std::string &query, const Handler &handler, const std::vector<cell> &data = {})
{
	g_publics["handler"] = handler;
	return Invoke("SQL_ThreadQuery", {tuple, "handler", query, Arg::raw(data), (int)data.size()}).ret;
}

static void TestConnect()
{
	std::string error;
	int code = 0;
	cell tuple = Tuple(), db = Connect(tuple, &error);
	ok("connect", db > 0);
	if (db <= 0) printf("   %s\n", error.c_str());
	eq("affinity", Invoke("SQL_GetAffinity", {B(12), 11}).out(0), "mysql");
	ok("set affinity mysql", Invoke("SQL_SetAffinity", {"mysql"}).ret == 1);
	ok("set affinity sqlite without the sqlite module", Invoke("SQL_SetAffinity", {"sqlite"}).ret == 0);
	ok("free database", Invoke("SQL_FreeHandle", {db}).ret == 1);
	Call c = Invoke("SQL_FreeHandle", {db});
	ok("double free raises a native error", c.ret == 0 && c.errors == 1);
	ok("tuple is not a database", Invoke("SQL_PrepareQuery", {tuple, "SELECT 1"}).errors == 1);
	Free(tuple);

	cell bad = Tuple(g_host, g_user, "wrong");
	ok("wrong password fails with 1045", Connect(bad, &error, &code) == 0 && code == 1045 && !error.empty());
	Free(bad);
	bad = Tuple("127.0.0.1:1", g_user, g_password);
	ok("refused port fails with 2002 or 2003", Connect(bad, &error, &code) == 0 && (code == 2002 || code == 2003));
	Free(bad);
	ok("connect with a dead tuple raises a native error", Invoke("SQL_Connect", {bad, B(1), B(64), 63}).errors == 1);

	tuple = Invoke("SQL_MakeDbTuple", {g_host, g_user, g_password, g_name}).ret;
	ok("tuple without the timeout argument", tuple > 0);
	Free(tuple);
}

static void TestQuery()
{
	cell db = Open();
	ok("drop", Run(db, "DROP TABLE IF EXISTS t"));
	cell q = Prepare(db, "CREATE TABLE t (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(64), score FLOAT, note TEXT) CHARACTER SET utf8mb4");
	ok("create", Execute(q) == 1);
	ok("no result set after create", Invoke("SQL_NumResults", {q}).ret == 0 && Invoke("SQL_MoreResults", {q}).ret == 0);
	ok("columns without a result set raise a native error", Invoke("SQL_NumColumns", {q}).errors == 1);
	Free(q);

	q = Prepare(db, "INSERT INTO t (name, score, note) VALUES ('first', 1.5, NULL)");
	ok("insert", Execute(q) == 1 && Invoke("SQL_AffectedRows", {q}).ret == 1 && Invoke("SQL_GetInsertId", {q}).ret == 1);
	ok("execute the same query again", Execute(q) == 1 && Invoke("SQL_GetInsertId", {q}).ret == 2);
	eq("query string", Invoke("SQL_GetQueryString", {q, B(256), 255}).out(0), "INSERT INTO t (name, score, note) VALUES ('first', 1.5, NULL)");
	ok("no error after success", QueryError(q).empty());
	Free(q);
	ok("insert with a long text", Run(db, "INSERT INTO t (name, score, note) VALUES ('third', -2.25, REPEAT('x', 3000))"));
	ok("insert with an empty text", Run(db, "INSERT INTO t (name, score, note) VALUES ('', 0, '')"));

	q = Prepare(db, "SELECT id, name, score, note FROM t ORDER BY id");
	ok("select", Execute(q) == 1);
	ok("row and column counts", Invoke("SQL_NumResults", {q}).ret == 4 && Invoke("SQL_NumColumns", {q}).ret == 4);
	eq("column name", Invoke("SQL_FieldNumToName", {q, 2, B(32), 31}).out(0), "score");
	ok("column number", Invoke("SQL_FieldNameToNum", {q, "note"}).ret == 3 && Invoke("SQL_FieldNameToNum", {q, "nope"}).ret == -1);
	ok("column name out of range raises a native error", Invoke("SQL_FieldNumToName", {q, 4, B(32), 31}).errors == 1);
	ok("read int", ReadInt(q, 0) == 1);
	eq("read string", ReadStr(q, 1), "first");
	Call c = Invoke("SQL_ReadResult", {q, 2, B(1)});
	ok("read float", c.ret == 1 && c.real(0) == 1.5f);
	ok("null column", Invoke("SQL_IsNull", {q, 3}).ret == 1 && ReadStr(q, 3).empty() && ReadInt(q, 3) == 0);
	ok("not null column", Invoke("SQL_IsNull", {q, 1}).ret == 0);
	ok("column out of range raises a native error", Invoke("SQL_ReadResult", {q, 4}).errors == 1 && Invoke("SQL_IsNull", {q, -1}).errors == 1);
	Invoke("SQL_NextRow", {q});
	Invoke("SQL_NextRow", {q});
	c = Invoke("SQL_ReadResult", {q, 3, B(101), Arg::raw({100})});
	ok("long text is cut to the buffer", c.out(0) == std::string(100, 'x') && c.guardsOk);
	Invoke("SQL_NextRow", {q});
	ok("empty string is not null", Invoke("SQL_IsNull", {q, 1}).ret == 0 && ReadStr(q, 1).empty());
	Invoke("SQL_NextRow", {q});
	ok("end of the result", Invoke("SQL_MoreResults", {q}).ret == 0);
	ok("next row past the end raises a native error", Invoke("SQL_NextRow", {q}).errors == 1);
	ok("read past the end raises a native error", Invoke("SQL_ReadResult", {q, 0}).errors == 1);
	ok("rewind", Invoke("SQL_Rewind", {q}).ret == 1 && ReadInt(q, 0) == 1);
	Free(q);

	q = Prepare(db, "SELECT id FROM t WHERE id > 1000");
	ok("empty result", Execute(q) == 1 && Invoke("SQL_NumResults", {q}).ret == 0 && Invoke("SQL_MoreResults", {q}).ret == 0);
	ok("empty result still has columns", Invoke("SQL_NumColumns", {q}).ret == 1);
	Free(q);

	q = Prepare(db, "UPDATE t SET score = 9 WHERE id <= 3");
	ok("affected rows", Execute(q) == 1 && Invoke("SQL_AffectedRows", {q}).ret == 3);
	Free(q);

	int code = 0;
	q = Prepare(db, "SELEC 1");
	ok("syntax error", Execute(q) == 0 && !QueryError(q, &code).empty() && code == 1064);
	Free(q);
	q = Prepare(db, "SELECT * FROM missing_table");
	ok("missing table", Execute(q) == 0 && !QueryError(q, &code).empty() && code == 1146);
	Free(q);
	ok("query after errors", One(db, "SELECT 5") == "5");
	Free(db);
}

static void TestMulti()
{
	cell db = Open(), q = Prepare(db, "SELECT 1; SELECT 2 UNION SELECT 3; SELECT 4");
	ok("multi execute", Execute(q) == 1 && ReadInt(q, 0) == 1);
	ok("second result set", Invoke("SQL_NextResultSet", {q}).ret == 1 && Invoke("SQL_NumResults", {q}).ret == 2 && ReadInt(q, 0) == 2);
	ok("third result set", Invoke("SQL_NextResultSet", {q}).ret == 1 && ReadInt(q, 0) == 4);
	ok("no fourth result set", Invoke("SQL_NextResultSet", {q}).ret == 0);
	ok("no result set left", Invoke("SQL_NumColumns", {q}).errors == 1);
	Free(q);
	q = Prepare(db, "SELECT 1; SELECT 2");
	Execute(q);
	Free(q);
	ok("unread result sets are dropped with the query", One(db, "SELECT 6") == "6");
	Free(db);
}

static void TestStatements()
{
	cell db = Open();
	ok("several statements without results", Run(db, "SET @a = 1; SET @b = 2"));
	eq("the connection still works after them", One(db, "SELECT @a + @b"), "3");
	Free(db);
}

static void TestUnread()
{
	cell db = Open(), q = Prepare(db, "SELECT 1; SELECT 2");
	ok("execute twice with unread result sets", Execute(q) == 1 && Execute(q) == 1 && ReadInt(q, 0) == 1);
	ok("another query while result sets are unread", One(db, "SELECT 7") == "7");
	ok("the first query keeps its row", ReadInt(q, 0) == 1 && Invoke("SQL_NextResultSet", {q}).ret == 0);
	Free(q);
	Free(db);
}

static void TestOutlive()
{
	cell db = Open(), q = Prepare(db, "SELECT 8");
	ok("execute before freeing the database", Execute(q) == 1);
	Free(db);
	ok("its rows outlive the database handle", ReadInt(q, 0) == 8);
	int code = 0;
	ok("executing it again fails", Execute(q) == 0 && !QueryError(q, &code).empty() && code == 2006);
	Free(q);
}

static void TestQuote()
{
	cell db = Open();
	const std::string nasty = "O'Reilly \"x\" \\ \n\r\x1a %s ;--";
	Call live = Invoke("SQL_QuoteString", {db, B(256), 255, nasty});
	Call offline = Invoke("SQL_QuoteString", {0, B(256), 255, nasty});
	eq("quote", live.out(0), "O\\'Reilly \\\"x\\\" \\\\ \\n\\r\\Z %s ;--");
	ok("quote returns the length", live.ret == (cell)live.out(0).size());
	eq("quote without a connection", offline.out(0), live.out(0));
	eq("quote keeps latin2 text", Invoke("SQL_QuoteString", {db, B(64), 63, "\xb3\xf3'\xbf"}).out(0), "\xb3\xf3\\'\xbf");
	eq("quote without a connection keeps latin2 text", Invoke("SQL_QuoteString", {0, B(64), 63, "\xb3\xf3'\xbf"}).out(0), "\xb3\xf3\\'\xbf");
	eq("quote without a connection keeps UTF-8 text", Invoke("SQL_QuoteString", {0, B(64), 63, "\xc5\x82'\xc3\xb3"}).out(0), "\xc5\x82\\'\xc3\xb3");
	eq("quoted text survives a round trip", One(db, "SELECT '" + live.out(0) + "'"), nasty);
	eq("quote with a format", Invoke("SQL_QuoteStringFmt", {db, B(64), 63, "a'b"}).out(0), "a\\'b");
	ok("longest text", Invoke("SQL_QuoteString", {0, B(8192), 8191, std::string(4095, '\'')}).ret == 8190);
	ok("quote with a dead handle raises a native error", Invoke("SQL_QuoteString", {9999, B(8), 7, "a"}).errors == 1);
	Free(db);
}

static void TestCharset()
{
	const std::string polish = "za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87";
	cell db = Open();
	eq("default charset", One(db, "SELECT @@character_set_client"), "latin1");
	eq("bytes written through the default charset come back unchanged", One(db, "SELECT '" + polish + "'"), polish);
	ok("charset on a connection", Invoke("SQL_SetCharset", {db, "utf8mb4"}).ret == 1);
	Invoke("SQL_SetCharset", {db, "utf8"});
	ok("utf8 on a connection", One(db, "SELECT @@character_set_client").compare(0, 4, "utf8") == 0);
	eq("text length counts characters in utf8", One(db, "SELECT CHAR_LENGTH('" + polish + "')"), "6");
	ok("unknown charset is refused", Invoke("SQL_SetCharset", {db, "nope"}).ret == 0);
	Free(db);

	cell tuple = Tuple();
	ok("charset on a tuple", Invoke("SQL_SetCharset", {tuple, "utf8"}).ret == 1 && Invoke("SQL_SetCharset", {tuple, "utf8"}).ret == 1);
	db = Connect(tuple);
	ok("the tuple charset reaches the connection", One(db, "SELECT @@character_set_client").compare(0, 4, "utf8") == 0);
	Free(db);
	std::string charset;
	ThreadQuery(tuple, "SELECT @@character_set_client", [&](const Event &e) { charset = ReadStr(e.query, 0); });
	ok("the tuple charset reaches a threaded query", WaitFor([&] { return !charset.empty(); }) && charset.compare(0, 4, "utf8") == 0);
	Free(tuple);
	ok("charset on a dead handle raises a native error", Invoke("SQL_SetCharset", {tuple, "utf8"}).errors == 1);
}

static void TestThread()
{
	cell tuple = Tuple();
	Event seen;
	int calls = 0;
	std::string text, query;
	bool null = false;
	ThreadQuery(tuple, "SELECT id, name, note FROM t ORDER BY id", [&](const Event &e) {
		seen = e;
		calls++;
		query = Invoke("SQL_GetQueryString", {e.query, B(256), 255}).out(0);
		null = Invoke("SQL_IsNull", {e.query, 2}).ret == 1;
		while (Invoke("SQL_MoreResults", {e.query}).ret) { text += ReadStr(e.query, 1) + ","; Invoke("SQL_NextRow", {e.query}); }
	}, { 7, -8, 9 });
	ok("thread query finishes", WaitFor([&] { return calls == 1; }));
	ok("thread success state", seen.state == 0 && seen.errcode == 0 && seen.error.empty());
	ok("thread data", seen.data == std::vector<cell>({ 7, -8, 9 }));
	ok("thread queue time", seen.time >= 0.0f && seen.time < 60.0f);
	eq("thread rows", text, "first,first,third,,");
	ok("thread null", null);
	eq("thread query string", query, "SELECT id, name, note FROM t ORDER BY id");
	ok("the query handle dies after the callback", Invoke("SQL_MoreResults", {seen.query}).errors == 1);

	calls = 0;
	int id = 0, affected = 0;
	ThreadQuery(tuple, "INSERT INTO t (name) VALUES ('threaded')", [&](const Event &e) {
		seen = e;
		calls++;
		id = Invoke("SQL_GetInsertId", {e.query}).ret;
		affected = Invoke("SQL_AffectedRows", {e.query}).ret;
	});
	ok("thread insert", WaitFor([&] { return calls == 1; }) && id == 5 && affected == 1);
	ok("a query without data gets no data from an earlier one", seen.data.empty());

	calls = 0;
	int code = 0;
	std::string error;
	ThreadQuery(tuple, "SELEC 1", [&](const Event &e) { seen = e; calls++; error = QueryError(e.query, &code); });
	ok("thread syntax error", WaitFor([&] { return calls == 1; }) && seen.state == -1 && seen.errcode == 1064 && code == 1064 && error == seen.error && !error.empty());

	calls = 0;
	cell bad = Tuple(g_host, g_user, "wrong");
	ThreadQuery(bad, "SELECT 1", [&](const Event &e) { seen = e; calls++; });
	ok("thread connect error", WaitFor([&] { return calls == 1; }) && seen.state == -2 && seen.errcode == 1045 && !seen.error.empty());
	Free(bad);

	calls = 0;
	ThreadQuery(tuple, "SELECT 1", [&](const Event &e) { Free(e.query); calls++; });
	ok("freeing the query in the callback", WaitFor([&] { return calls == 1; }));

	Call c = Invoke("SQL_ThreadQuery", {tuple, "missing", "SELECT 1", "", 0});
	ok("unknown callback raises a native error", c.ret == 0 && c.errors == 1);
	c = Invoke("SQL_ThreadQuery", {9999, "handler", "SELECT 1", "", 0});
	ok("thread query with a dead tuple raises a native error", c.ret == 0 && c.errors == 1);
	Free(tuple);
}

static void TestOrder()
{
	cell tuple = Tuple();
	std::string order, want;
	for (int i = 0; i < 40; i++) {
		want += std::to_string(i) + ",";
		ThreadQuery(tuple, "SELECT " + std::to_string(i), [&](const Event &e) { order += ReadStr(e.query, 0) + ","; });
	}
	usleep(1500000);
	ok("forty queries finish", WaitFor([&] { return order.size() >= want.size(); }));
	eq("callbacks keep the query order", order, want);
	ok("every callback forward is released", g_forwards.empty());
	Free(tuple);
}

static void TestCallbackHandle()
{
	cell tuple = Tuple(), stolen = 0;
	int calls = 0;
	ThreadQuery(tuple, "SELECT 1", [&](const Event &e) { Free(e.query); stolen = Tuple(); calls++; });
	WaitFor([&] { return calls == 1; });
	ok("a handle made in the callback survives it", Invoke("SQL_FreeHandle", {stolen}).ret == 1);
	Free(tuple);
}

static void TestCallbackExecute()
{
	cell tuple = Tuple();
	int calls = 0;
	Call c = {};
	ThreadQuery(tuple, "SELECT 1", [&](const Event &e) { c = Invoke("SQL_Execute", {e.query}); calls++; });
	WaitFor([&] { return calls == 1; });
	ok("executing a threaded query raises a native error", c.ret == 0 && c.errors == 1);
	Free(tuple);
}

static void TestThreadStatements()
{
	cell tuple = Tuple();
	int calls = 0;
	ThreadQuery(tuple, "SET @a = 1; INSERT INTO t (name) VALUES ('multi'); SELECT 1", [&](const Event &e) { calls++; });
	WaitFor([&] { return calls == 1; });
	cell db = Open();
	eq("every statement of a threaded query runs", One(db, "SELECT COUNT(*) FROM t WHERE name = 'multi'"), "1");
	Free(db);
	Free(tuple);
}

static void TestMapChange()
{
	cell tuple = Tuple();
	int calls = 0;
	for (int i = 0; i < 10; i++)
		ThreadQuery(tuple, "SELECT 1", [&](const Event &e) { calls += e.state == 0; });
	g_module.pluginsUnloading();
	ok("a map change finishes the queue", calls == 10);
	ok("no thread query while plugins unload", Invoke("SQL_ThreadQuery", {tuple, "handler", "SELECT 1", "", 0}).errors == 1);
	g_module.pluginsUnloaded();
	MapStart();
}

static void TestMapHandles()
{
	cell tuple = Tuple(), db = Open(), query = Prepare(db, "SELECT 1"), old = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(64), 63}).ret;
	MapEnd();
	bool dead = true;
	for (cell h : { tuple, db, query, old })
		dead = dead && Invoke("SQL_FreeHandle", {h}).ret == 0;
	ok("every plugin handle is released on a map change", dead);
	MapStart();
}

static void TestDeadServer()
{
	int calls = 0;
	cell unreachable = Tuple("10.255.255.1:3306", g_user, g_password, 2);
	for (int i = 0; i < 20; i++)
		ThreadQuery(unreachable, "SELECT 1", [&](const Event &e) { calls += e.state == -2 && e.errcode && !e.error.empty(); });
	auto start = std::chrono::steady_clock::now();
	MapEnd();
	double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	ok("an unreachable server delays a map change by one timeout (" + std::to_string(seconds) + " s)", calls == 20 && seconds < 6.0);
	MapStart();
}

static void TestMapLoop()
{
	for (int i = 0; i < 200; i++) { MapEnd(); MapStart(); }
	ok("two hundred map changes", true);
}

static void TestThreadNextResult()
{
	cell tuple = Tuple();
	int calls = 0, next = -1;
	ThreadQuery(tuple, "SELECT 1; SELECT 2", [&](const Event &e) { next = Invoke("SQL_NextResultSet", {e.query}).ret; calls++; });
	ok("a threaded query has only the first result set", WaitFor([&] { return calls == 1; }) && next == 0);
	Free(tuple);
}

static std::string ThreadOne(cell tuple, const std::string &query)
{
	std::string result;
	int calls = 0;
	ThreadQuery(tuple, query, [&](const Event &e) {
		result = e.state ? "<" + e.error + ">" : Invoke("SQL_NumResults", {e.query}).ret ? ReadStr(e.query, 0) : "";
		calls++;
	});
	return WaitFor([&] { return calls == 1; }) ? result : "<timeout>";
}

static const char g_connectionId[] = "SELECT CONNECTION_ID()";

static bool OldServer(cell db)
{
	return One(db, "SELECT VERSION()").compare(0, 4, "5.6.") == 0;
}

static cell OpenPool()
{
	cell db = Open();
	Run(db, "DROP TABLE IF EXISTS pool");
	Run(db, "CREATE TABLE pool (id INT AUTO_INCREMENT PRIMARY KEY, v INT) ENGINE=InnoDB");
	Run(db, "INSERT INTO pool (v) VALUES (1)");
	return db;
}

static void TestReuse()
{
	static const char session[] = "SELECT CONCAT_WS('|', @@character_set_client, @@character_set_results, @@collation_connection, @@sql_mode,"
		" @@autocommit, DATABASE(), IFNULL(@leak, 'none'), LAST_INSERT_ID(), @@time_zone)";
	cell tuple = Tuple(), db = OpenPool();

	cell fresh = Open();
	std::string first = ThreadOne(tuple, g_connectionId), clean = One(fresh, session);
	Free(fresh);
	if (OldServer(db)) {
		ok("an old server gets a connection for every query", ThreadOne(tuple, g_connectionId) != first);
		Free(tuple);
		Free(db);
		return;
	}
	eq("threaded queries share a connection", ThreadOne(tuple, g_connectionId), first);
	ThreadOne(tuple, "INSERT INTO pool (v) VALUES (2); SET @leak = 1, sql_mode = 'ANSI', autocommit = 0, time_zone = '+03:00';"
		" SET NAMES latin2; CREATE TEMPORARY TABLE pool_tmp (a INT); DO GET_LOCK('pool', 0); USE information_schema");
	eq("the session is reset after a query", ThreadOne(tuple, session), clean);
	ok("temporary tables do not survive", ThreadOne(tuple, "SELECT * FROM pool_tmp")[0] == '<');
	eq("user locks do not survive", One(db, "SELECT IS_FREE_LOCK('pool')"), "1");
	eq("the same connection did all that", ThreadOne(tuple, g_connectionId), first);
	Free(tuple);
	Free(db);
}

static void TestTransaction()
{
	cell tuple = Tuple(), db = OpenPool();
	ThreadOne(tuple, "START TRANSACTION; UPDATE pool SET v = 100 WHERE id = 1");
	usleep(200000);
	Run(db, "SET innodb_lock_wait_timeout = 1");
	ok("an open transaction releases its locks", Run(db, "UPDATE pool SET v = v + 1 WHERE id = 1"));
	eq("an open transaction is rolled back", One(db, "SELECT v FROM pool WHERE id = 1"), "2");
	Free(tuple);
	Free(db);
}

static void TestLostConnection()
{
	cell tuple = Tuple(), db = OpenPool();
	bool old = OldServer(db);
	for (int pause : { 100000, 1300000 }) {
		std::string before = ThreadOne(tuple, g_connectionId);
		usleep(pause);
		if (!old) eq("the connection survives a pause", ThreadOne(tuple, g_connectionId), before);
		Run(db, "KILL " + before);
		usleep(pause);
		eq("a query after a lost connection runs", ThreadOne(tuple, "INSERT INTO pool (v) VALUES (" + std::to_string(pause) + ")"), "");
		eq("it runs once", One(db, "SELECT COUNT(*) FROM pool WHERE v = " + std::to_string(pause)), "1");
		ok("on a new connection", ThreadOne(tuple, g_connectionId) != before);
	}
	Free(tuple);
	Free(db);
}

static void TestQueryLimit()
{
	cell slow = Tuple(g_host, g_user, g_password, 1);
	ok("a query over the limit fails", ThreadOne(slow, "SELECT SLEEP(3)")[0] == '<');
	eq("the next one works", ThreadOne(slow, "SELECT 5"), "5");
	Free(slow);
}

static void TestPoolCharset()
{
	cell tuple = Tuple(), utf = Tuple();
	Invoke("SQL_SetCharset", {utf, "utf8mb4"});
	for (int i = 0; i < 3; i++)
		eq("SQL_SetCharset holds on a reused connection", ThreadOne(utf, "SELECT @@character_set_client"), "utf8mb4");
	eq("and does not leak to another tuple", ThreadOne(tuple, "SELECT @@character_set_client"), "latin1");
	Free(utf);
	Free(tuple);
}

static void TestInitConnect()
{
	std::string admin = Env("DB_ADMIN");
	if (admin.empty())
		return;

	cell root = Tuple(g_host, admin, g_password), super = Connect(root);
	ok("init_connect is set", Run(super, "SET GLOBAL init_connect = 'SET @hook = 7'"));
	MapEnd();
	MapStart();
	cell tuple = Tuple();
	std::string before = ThreadOne(tuple, g_connectionId);
	ok("init_connect turns reuse off", ThreadOne(tuple, g_connectionId) != before);
	eq("init_connect runs for every query", ThreadOne(tuple, "SELECT @hook"), "7");
	super = Connect(Tuple(g_host, admin, g_password));
	ok("init_connect is cleared", Run(super, "SET GLOBAL init_connect = ''"));
	Free(super);
	Free(tuple);
}

static void TestPoolLimit()
{
	cell db = Open();
	if (OldServer(db)) {
		Free(db);
		return;
	}
	for (int i = 0; i < 12; i++) {
		cell many = Tuple(g_host, g_user, g_password, 10 + i);
		ThreadOne(many, "SELECT 1");
		Free(many);
	}
	usleep(300000);
	const std::string count = "SELECT COUNT(*) FROM information_schema.processlist WHERE user = '" + g_user + "' AND command = 'Sleep'";
	eq("eight idle connections stay open", One(db, count), "8");
	if (!Env("TEST_SLOW").empty()) {
		sleep(7);
		eq("idle connections close", One(db, count), "0");
	}
	MapEnd();
	usleep(300000);
	MapStart();
	db = Open();
	eq("a map change closes them", One(db, count), "0");
	Free(db);
}

static void TestDbi()
{
	Call c = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(256), 255});
	cell sql = c.ret;
	ok("dbi connect", sql > 0);
	eq("dbi type", Invoke("dbi_type", {B(12), 11}).out(0), "mysql");
	c = Invoke("dbi_connect", {g_host, g_user, "wrong", g_name, B(256), 255});
	ok("dbi wrong password", c.ret == 0 && !c.out(0).empty());

	cell res = Invoke("dbi_query", {sql, "SELECT id, name, score FROM t ORDER BY id LIMIT 2"}).ret;
	ok("dbi query", res > 0 && Invoke("dbi_num_rows", {res}).ret == 2 && Invoke("dbi_num_fields", {res}).ret == 3);
	ok("dbi first row", Invoke("dbi_nextrow", {res}).ret == 1 && Invoke("dbi_field", {res, 1}).ret == 1);
	eq("dbi string field", Invoke("dbi_field", {res, 2, B(32), 31}).out(0), "first");
	eq("dbi string result", Invoke("dbi_result", {res, "name", B(32), 31}).out(0), "first");
	ok("dbi float field", Invoke("dbi_field", {res, 3, B(1)}).real(0) == 9.0f);
	eq("dbi field name", Invoke("dbi_field_name", {res, 2, B(32), 31}).out(0), "name");
	ok("dbi unknown column raises a native error", Invoke("dbi_result", {res, "nope"}).errors == 1);
	ok("dbi column out of range raises a native error", Invoke("dbi_field", {res, 4}).errors == 1);
	ok("dbi end of rows", Invoke("dbi_nextrow", {res}).ret == 1 && Invoke("dbi_nextrow", {res}).ret == 0);
	c = Invoke("dbi_free_result", {Arg::raw({res})});
	ok("dbi free result clears the handle", c.ret == 1 && c.num(0) == 0);
	ok("dbi query without rows", Invoke("dbi_query", {sql, "UPDATE t SET score = 1 WHERE id = 1"}).ret == 0);
	c = Invoke("dbi_query2", {sql, B(1), "UPDATE t SET score = 3 WHERE id <= 2"});
	ok("dbi query2 returns affected rows", c.ret == 0 && c.num(0) == 2);
	ok("dbi bad query", Invoke("dbi_query", {sql, "SELEC"}).ret == -1);
	c = Invoke("dbi_error", {sql, B(256), 255});
	ok("dbi error", c.ret == 1064 && !c.out(0).empty());
	c = Invoke("dbi_close", {Arg::raw({sql})});
	ok("dbi close clears the handle", c.ret == 1 && c.num(0) == 0);
}

static std::string Cipher(const std::string &user, std::string &error, const std::string &host = g_host)
{
	cell tuple = Tuple(host, user, g_password), db = Connect(tuple, &error);
	Free(tuple);
	if (!db) return "<failed>";
	cell q = Prepare(db, "SHOW STATUS LIKE 'Ssl_cipher'");
	Execute(q);
	std::string cipher = ReadStr(q, 1);
	Free(q);
	Free(db);
	return cipher;
}

static void TestSettings()
{
	std::string error, certs = Env("DB_CERTS"), ed = Env("DB_ED25519"), remote = Env("DB_REMOTE");

	if (!remote.empty()) {
		ok("tls is off by default", Cipher(g_user, error, remote).empty());
		g_localinfo["mysql_tls"] = "auto";
		std::string cipher = Cipher(g_user, error, remote);
		ok("mysql_tls auto encrypts a remote connection (" + cipher + ")", !cipher.empty() && cipher != "<failed>");
		cell tuple = Tuple(remote, g_user, g_password);
		std::string id = ThreadOne(tuple, "SELECT CONNECTION_ID()");
		ok("an encrypted connection is reused", id[0] != '<' && ThreadOne(tuple, "SELECT CONNECTION_ID()") == id);
		Free(tuple);
		ok("mysql_tls auto skips a local connection", Cipher(g_user, error).empty());
	}
	g_localinfo["mysql_tls"] = "off";
	ok("mysql_tls off", Cipher(g_user, error).empty());
	if (!certs.empty()) {
		g_localinfo["mysql_tls"] = "verify";
		g_localinfo["mysql_tls_ca"] = certs + "/ca.pem";
		std::string cipher = Cipher(g_user, error);
		ok("mysql_tls verify with the right ca", !cipher.empty() && cipher != "<failed>");
		g_localinfo["mysql_tls_ca"] = certs + "/other.pem";
		ok("mysql_tls verify refuses another ca (" + error + ")", Cipher(g_user, error) == "<failed>" && !error.empty());
	}
	g_localinfo["mysql_tls"] = "maybe";
	ok("bad mysql_tls is an error", Cipher(g_user, error) == "<failed>" && error.find("mysql_tls") != std::string::npos);
	g_localinfo.clear();
	if (!ed.empty()) {
		ok("ed25519 account", Cipher(ed, error) != "<failed>");
		cell tuple = Tuple(g_host, ed, g_password);
		std::string id = ThreadOne(tuple, "SELECT CONNECTION_ID()");
		ok("an ed25519 connection is reused", id[0] != '<' && ThreadOne(tuple, "SELECT CONNECTION_ID()") == id);
		Free(tuple);
	}

	g_localinfo["mysql_charset"] = "utf8mb4";
	cell db = Open();
	eq("mysql_charset", One(db, "SELECT @@character_set_client"), "utf8mb4");
	g_localinfo.clear();
	ok("local infile is refused", !Run(db, "LOAD DATA LOCAL INFILE '/etc/hostname' INTO TABLE t (name)"));
	Free(db);
}

static void TestEmptyNextSet()
{
	cell db = Open(), q = Prepare(db, "SELECT 1; SELECT 2 FROM t WHERE id < 0");
	Execute(q);
	ok("an empty second result set", Invoke("SQL_NextResultSet", {q}).ret == 1 && Invoke("SQL_NumResults", {q}).ret == 0);
	ok("has no row to read", Invoke("SQL_MoreResults", {q}).ret == 0);
	Free(q);
	Free(db);
}

static void TestMixedStatements()
{
	cell db = Open(), q = Prepare(db, "SELECT 1; SET @a = 1; SELECT 2");
	ok("a statement without a result ends the result sets", Execute(q) == 1 && Invoke("SQL_NextResultSet", {q}).ret == 0);
	Free(q);
	eq("the connection still works after it", One(db, "SELECT 9"), "9");
	Free(db);
}

static void TestLateError()
{
	const std::string query = "SELECT IF(a.id = 3, (SELECT b.id FROM t b WHERE b.id <= a.id), 1) FROM t a ORDER BY a.id";
	cell tuple = Tuple(), db = Open(), q = Prepare(db, query);
	int code = 0, calls = 0;
	ok("an error while reading rows fails the query", Execute(q) == 0);
	std::string error = QueryError(q, &code);
	ok("it has a code and a text", code == 1242 && !error.empty());
	Event seen;
	ThreadQuery(tuple, query, [&](const Event &e) { seen = e; calls++; });
	ok("a threaded query reports it too", WaitFor([&] { return calls == 1; }) && seen.state == -1 && seen.errcode == 1242 && !seen.error.empty());
	Free(q);
	Free(db);
	Free(tuple);
}

static void TestReconnect()
{
	cell db = Open(), other = Open();
	Invoke("SQL_SetCharset", {db, "utf8mb4"});
	std::string id = One(db, "SELECT CONNECTION_ID()");
	Run(other, "KILL " + id);
	usleep(100000);
	std::string now = One(db, "SELECT CONNECTION_ID()");
	ok("a lost connection reconnects", now != id && now[0] != '<');
	eq("with the charset from SQL_SetCharset", One(db, "SELECT @@character_set_client"), "utf8mb4");
	Free(other);
	Free(db);
}

static void TestQuoteCut()
{
	cell db = Open();
	for (cell handle : { db, 0 }) {
		eq("quote cuts a long text", Invoke("SQL_QuoteString", {handle, B(4), 3, "abcdef"}).out(0), "abc");
		eq("quote does not cut an escape in half", Invoke("SQL_QuoteString", {handle, B(4), 3, "ab'"}).out(0), "ab");
		eq("quote keeps a whole escape at the end", Invoke("SQL_QuoteString", {handle, B(5), 4, "ab\\'"}).out(0), "ab\\\\");
	}
	eq("quote with a format does not cut an escape in half", Invoke("SQL_QuoteStringFmt", {db, B(4), 3, "ab'"}).out(0), "ab");
	Free(db);
}

static void TestDbiError()
{
	std::vector<void *> blocks;
	for (int i = 0; i < 64; i++) {
		blocks.push_back(malloc(264));
		memset(blocks.back(), 'x', 264);
	}
	for (void *block : blocks) free(block);
	cell sql = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(256), 255}).ret;
	Call c = Invoke("dbi_error", {sql, B(256), 255});
	ok("dbi error before any query is empty", c.ret == 0 && c.out(0).empty());
	Invoke("dbi_close", {Arg::raw({sql})});
}

static int Leaked(int runs, const std::function<void()> &body)
{
	for (int i = 0; i < 10; i++) body();
	int before = mallinfo().uordblks;
	for (int i = 0; i < runs; i++) body();
	return (mallinfo().uordblks - before) / runs;
}

static void TestLeaks()
{
	cell tuple = Tuple(), bad = Tuple("127.0.0.1:1", g_user, g_password);
	cell sql = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(256), 255}).ret;
	int bytes = Leaked(200, [&] { Connect(bad); });
	ok("a failed connection leaks no memory (" + std::to_string(bytes) + " bytes)", bytes < 8);
	bytes = Leaked(200, [&] { Invoke("dbi_query", {sql, "SELEC"}); });
	ok("a failed dbi query leaks no memory (" + std::to_string(bytes) + " bytes)", bytes < 8);
	bytes = Leaked(200, [&] { Invoke("SQL_SetCharset", {tuple, "utf8"}); Invoke("SQL_SetCharset", {tuple, "latin1"}); });
	ok("changing a tuple charset leaks no memory (" + std::to_string(bytes) + " bytes)", bytes < 8);
	Invoke("dbi_close", {Arg::raw({sql})});
	Free(tuple);
	Free(bad);
}

static double Seconds(const std::function<void()> &body)
{
	auto start = std::chrono::steady_clock::now();
	body();
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

static int Dial()
{
	int server = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in db = {};
	db.sin_family = AF_INET;
	db.sin_port = htons(atoi(g_host.substr(g_host.find(':') + 1).c_str()));
	db.sin_addr.s_addr = inet_addr(g_host.substr(0, g_host.find(':')).c_str());
	connect(server, (sockaddr *)&db, sizeof db);
	return server;
}

struct Proxy {
	std::atomic<bool> freeze{false};
	std::atomic<int> connections{0};
	int listener = -1, port = 0;
	Proxy()
	{
		listener = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in a = {};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		bind(listener, (sockaddr *)&a, sizeof a);
		listen(listener, 16);
		socklen_t len = sizeof a;
		getsockname(listener, (sockaddr *)&a, &len);
		port = ntohs(a.sin_port);
		std::thread([this] {
			while (true) {
				int c = accept(listener, nullptr, nullptr);
				if (c < 0) return;
				connections++;
				std::thread([this, c] { Pump(c); }).detach();
			}
		}).detach();
	}
	void Pump(int c)
	{
		int s = Dial();
		bool dead = false;
		while (true) {
			pollfd p[2] = { { c, POLLIN, 0 }, { s, POLLIN, 0 } };
			poll(p, 2, 50);
			if (freeze) dead = true;
			if (dead) { usleep(50000); continue; }
			for (int i = 0; i < 2; i++) {
				if (!(p[i].revents & (POLLIN | POLLHUP))) continue;
				char buf[4096];
				ssize_t n = read(p[i].fd, buf, sizeof buf);
				if (n <= 0) { close(c); close(s); return; }
				if (write(p[1 - i].fd, buf, n) < 0) {}
			}
		}
	}
};

static cell Admin()
{
	cell tuple = Tuple(g_host, Env("DB_ADMIN"), g_password), db = Connect(tuple, &g_lastError);
	Free(tuple);
	return db;
}

static void TestForgottenQuery()
{
	cell watch = Admin(), db = Open();
	std::string id = One(db, "SELECT CONNECTION_ID()");
	cell q = Prepare(db, "SELECT GET_LOCK('forgotten', 0)");
	Execute(q);
	Free(db);
	usleep(300000);
	eq("freeing the database closes the connection while a query handle is open", One(watch, "SELECT COUNT(*) FROM information_schema.processlist WHERE id = " + id), "0");
	eq("and releases its locks", One(watch, "SELECT IS_FREE_LOCK('forgotten')"), "1");
	ok("the query handle still has its row", ReadInt(q, 0) == 1);
	Free(q);
	Free(watch);
}

static void TestHostileReconnect()
{
	int listener = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in a = {};
	socklen_t len = sizeof a;
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(listener, (sockaddr *)&a, sizeof a);
	getsockname(listener, (sockaddr *)&a, &len);
	listen(listener, 4);
	pid_t pid = fork();
	if (pid == 0) {
		int client = accept(listener, nullptr, nullptr), server = Dial();
		char buf[4096];
		pollfd p[2] = { { client, POLLIN, 0 }, { server, POLLIN, 0 } };
		while (poll(p, 2, 500) > 0) {
			for (int i = 0; i < 2; i++) {
				ssize_t n = p[i].revents ? read(p[i].fd, buf, sizeof buf) : 0;
				if (n > 0 && write(p[1 - i].fd, buf, n) < 0) _exit(1);
			}
		}
		close(client);
		client = accept(listener, nullptr, nullptr);
		static const char packet[] = "\x0f\x00\x00\x00\xff\x15\x04%s%s%s%s%s%n";
		if (write(client, packet, sizeof packet - 1) < 0) {}
		sleep(5);
		_exit(0);
	}
	cell db = Connect(Tuple("127.0.0.1:" + std::to_string(ntohs(a.sin_port)), g_user, g_password, 2), &g_lastError);
	ok("connect through the fake server", db > 0);
	usleep(800000);
	eq("an error text from a reconnect is not a format string", One(db, "SELECT 5"), "<%s%s%s%s%s%n>");
	kill(pid, SIGKILL);
	waitpid(pid, nullptr, 0);
	close(listener);
}

static void TestDnsFailure()
{
	res_init();
	_res.nscount = 1;
	_res.nsaddr_list[0].sin_family = AF_INET;
	_res.nsaddr_list[0].sin_port = htons(53);
	inet_aton("127.0.0.9", &_res.nsaddr_list[0].sin_addr);
	std::string error;
	int code = 0;
	auto start = std::chrono::steady_clock::now();
	Connect(Tuple("db.example.com", g_user, g_password, 2), &error, &code);
	double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	ok("a DNS failure does not hold the server (" + std::to_string(seconds) + " s)", code == 2005 && seconds < 1.0);
}

static void TestLaterErrors()
{
	for (const char *query : { "SELECT 1; BOGUS", "SELECT 1; SELECT * FROM missing_table" }) {
		cell db = Open(), q = Prepare(db, query);
		int code = 0;
		ok("the first statement works", Execute(q) == 1 && Invoke("SQL_NextResultSet", {q}).ret == 0);
		std::string error = QueryError(q, &code);
		ok(std::string("an error of the second one is reported: ") + query, code != 0 && !error.empty());
		Free(q);
		Free(db);
	}
	cell db = Open(), root = Admin(), q = Prepare(db, "SELECT CONNECTION_ID(); SELECT SLEEP(5)");
	int code = 0;
	Execute(q);
	Run(root, "KILL " + ReadStr(q, 0));
	ok("a connection lost between result sets is reported", Invoke("SQL_NextResultSet", {q}).ret == 0 && !QueryError(q, &code).empty() && code != 0);
	Free(q);
	Free(db);
	cell tuple = Tuple();
	Event seen;
	int calls = 0;
	ThreadQuery(tuple, "SET @a = 1; BOGUS", [&](const Event &e) { seen = e; calls++; });
	ok("a threaded query reports an error of a later statement", WaitFor([&] { return calls == 1; }) && seen.state == -1 && !seen.error.empty());
	Free(tuple);
}

static void TestQuoteCutModes()
{
	cell db = Open();
	Run(db, "SET sql_mode = 'NO_BACKSLASH_ESCAPES'");
	eq("a doubled quote is not cut in half", Invoke("SQL_QuoteString", {db, B(4), 3, "ab'"}).out(0), "ab");
	eq("a plain backslash at the cut stays", Invoke("SQL_QuoteString", {db, B(4), 3, "ab\\cd"}).out(0), "ab\\");
	Run(db, "SET sql_mode = ''");
	Invoke("SQL_SetCharset", {db, "gbk"});
	eq("a gbk character that ends in a backslash stays", Invoke("SQL_QuoteString", {db, B(5), 4, "ab\xb5\x5c" "cd"}).out(0), "ab\xb5\x5c");
	Free(db);
}

static void TestReexecute()
{
	cell db = Open(), q = Prepare(db, "SELECT 1; SELECT 2");
	ok("two executes", Execute(q) == 1 && Invoke("SQL_NextResultSet", {q}).ret == 1 && Execute(q) == 1 && ReadInt(q, 0) == 1);
	ok("the second execute has both result sets", Invoke("SQL_NextResultSet", {q}).ret == 1 && ReadInt(q, 0) == 2);
	Free(q);
	Free(db);
}

static void TestDriver(bool freeDatabase)
{
	SqlFunctions *funcs = static_cast<SqlFunctions *>(g_driverFuncs);
	SourceMod::DatabaseInfo info;
	std::string host = g_host.substr(0, g_host.find(':'));
	info.host = host.c_str();
	info.port = atoi(g_host.substr(g_host.find(':') + 1).c_str());
	info.user = g_user.c_str();
	info.pass = g_password.c_str();
	info.database = g_name.c_str();
	char error[256] = "";
	SourceMod::IDatabase *db = funcs->driver->Connect(&info, nullptr, error, sizeof error);
	SourceMod::IQuery *q = db->PrepareQuery("SELECT 1; SELECT 2");
	SourceMod::QueryInfo result = {};
	q->ExecuteR(&result, error, sizeof error);
	q->FreeHandle();
	if (freeDatabase) db->FreeHandle();
	if (freeDatabase)
		ok("an ExecuteR result keeps its row without its database", result.rs->GetRow()->GetInt(0) == 1 && !result.rs->NextResultSet());
	else
		ok("an ExecuteR result keeps its result sets after its query", result.rs->NextResultSet() && result.rs->GetRow()->GetInt(0) == 2);
	result.rs->FreeHandle();
	if (!freeDatabase) db->FreeHandle();
}

static void TestDriverResult() { TestDriver(false); }
static void TestDriverResultAlone() { TestDriver(true); }

static void TestDriverNoInfo()
{
	SqlFunctions *funcs = static_cast<SqlFunctions *>(g_driverFuncs);
	SourceMod::DatabaseInfo info;
	std::string host = g_host.substr(0, g_host.find(':'));
	info.host = host.c_str();
	info.port = atoi(g_host.substr(g_host.find(':') + 1).c_str());
	info.user = g_user.c_str();
	info.pass = g_password.c_str();
	info.database = g_name.c_str();
	char error[256] = "";
	SourceMod::IDatabase *db = funcs->driver->Connect(&info, nullptr, error, sizeof error);
	SourceMod::IQuery *q = db->PrepareQuery("SELECT 1");
	ok("Execute without a QueryInfo", q->Execute(nullptr, error, sizeof error));
	q->FreeHandle();
	db->FreeHandle();
}

static void TestFormatLimit()
{
	cell db = Open(), sql = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(64), 63}).ret, tuple = Tuple();
	const std::string reset = "UPDATE cut SET v = 0";
	const std::string count = "SELECT CONCAT(SUM(v = 7), '/', SUM(v = 7 AND id <> 1)) FROM cut", head = "UPDATE cut SET v = 7, note = '", tail = " WHERE id = 1";
	auto query = [&](size_t limit) { return head + std::string(limit - head.size() - 1, 'x') + "'" + tail; };

	Run(db, "DROP TABLE IF EXISTS cut");
	Run(db, "CREATE TABLE cut (id INT, v INT, note TEXT)");
	Run(db, "INSERT INTO cut VALUES (1, 0, ''), (2, 0, ''), (3, 0, '')");
	Run(db, query(4095));
	eq("a query over 4095 characters keeps its WHERE", One(db, count), "1/0");
	Run(db, reset);
	cell q = Invoke("SQL_PrepareQuery", {db, "%s", query(4095)}).ret;
	Execute(q);
	Free(q);
	eq("passed as %s too", One(db, count), "1/0");
	Run(db, reset);
	Call c = Invoke("SQL_PrepareQuery", {db, "%s%s", query(4095), " "});
	ok("a formatted query over 4095 characters raises a native error", c.ret == 0 && c.errors == 1);
	if (c.ret > 0) { Execute(c.ret); Free(c.ret); }
	eq("and does not run", One(db, count), "0/0");
	Run(db, reset);
	Invoke("dbi_query", {sql, "%s", query(4095)});
	eq("dbi_query keeps its WHERE", One(db, count), "1/0");
	Run(db, reset);
	ThreadOne(tuple, query(16383));
	eq("a threaded query over 16383 characters keeps its WHERE", One(db, count), "1/0");
	Run(db, "DROP TABLE cut");
	Invoke("dbi_close", {Arg::raw({sql})});
	Free(tuple);
	Free(db);
}

static void TestQuoteReturn()
{
	cell db = Open();
	for (cell handle : { db, 0 }) {
		Call c = Invoke("SQL_QuoteString", {handle, B(17), 16, "0123456789'0123456789"});
		ok("quote returns the length that is in the buffer", c.ret == (cell)c.out(0).size());
	}
	Free(db);
}

static void TestQuoteLong()
{
	cell db = Open();
	for (cell handle : { db, 0 }) {
		Call c = Invoke("SQL_QuoteString", {handle, B(8192), 8191, std::string(4096, 'a')});
		ok("quote of 4096 plain characters into 8192 cells", c.ret == 4096);
	}
	Free(db);
}

static void TestQuoteAppend()
{
	cell base = Alloc(128), *query = GetAddr(nullptr, base);
	for (int i = 0; i < 128; i++) query[i] = i < 32 ? 0 : GUARD_VALUE;
	int len = 0;
	for (int i = 0; i < 3; i++) {
		cell text = Alloc(64);
		SetStr(nullptr, text, "0123456789'0123456789", 63);
		cell params[5] = { 16, 0, base + len * 4, 31 - len, text };
		len += g_natives["SQL_QuoteString"](nullptr, params);
	}
	int overwritten = 0;
	for (int i = 32; i < 128; i++) overwritten += query[i] != GUARD_VALUE;
	ok("appending quoted strings stays inside the buffer", overwritten == 0);
}

static void TestUtf8Cut()
{
	const std::string name = "Zaz\xC3\xB3\xC5\x82\xC4\x87";
	cell db = Open();
	Invoke("SQL_SetCharset", {db, "utf8mb4"});
	Run(db, "DROP TABLE IF EXISTS cut8");
	Run(db, "CREATE TABLE cut8 (name VARCHAR(64)) CHARACTER SET utf8mb4");
	std::string quoted = Invoke("SQL_QuoteString", {db, B(7), 6, name}).out(0);
	ok("insert of a quoted name cut at 6 bytes", Run(db, "INSERT INTO cut8 VALUES ('" + quoted + "')"));
	Run(db, "INSERT INTO cut8 VALUES ('" + name + "')");
	cell q = Prepare(db, "SELECT name FROM cut8 ORDER BY LENGTH(name) DESC");
	Execute(q);
	std::string read = ReadStr(q, 0, 6);
	eq("read keeps whole characters", read, "Zaz\xC3\xB3");
	ok("a read name can be written back", Run(db, "INSERT INTO cut8 VALUES ('" + read + "')"));
	Free(q);
	Free(db);
}

static void TestGbkCut()
{
	cell db = Open();
	ok("gbk", Invoke("SQL_SetCharset", {db, "gbk"}).ret == 1);
	std::string out = Invoke("SQL_QuoteString", {db, B(4), 3, "\xbf\x5c'x"}).out(0);
	ok("gbk quote cut closes the string", One(db, "SELECT HEX('" + out + "')")[0] != '<');
	Free(db);
}

static void TestBigNumbers()
{
	cell db = Open(), q = Prepare(db, "SELECT CAST(3232235777 AS UNSIGNED), 4294967295, 4294967296, -2147483648, -2147483649, 2147483647, 1e3");
	Execute(q);
	ok("numbers up to 4294967295 keep their bits", ReadInt(q, 0) == (cell)3232235777u && ReadInt(q, 1) == -1);
	ok("larger ones stop at the limit", ReadInt(q, 2) == 2147483647 && ReadInt(q, 4) == -2147483647 - 1);
	ok("numbers in range do not change", ReadInt(q, 3) == -2147483647 - 1 && ReadInt(q, 5) == 2147483647 && ReadInt(q, 6) == 1000);
	Free(q);
	Run(db, "DROP TABLE IF EXISTS big");
	Run(db, "CREATE TABLE big (id BIGINT UNSIGNED AUTO_INCREMENT PRIMARY KEY, v INT) AUTO_INCREMENT = 3000000000");
	q = Prepare(db, "INSERT INTO big (v) VALUES (1)");
	Execute(q);
	ok("a large insert id equals the same id read back", Invoke("SQL_GetInsertId", {q}).ret == atoi(One(db, "SELECT CAST(id AS SIGNED) - 4294967296 FROM big").c_str()));
	Free(q);
	Run(db, "DROP TABLE big");
	Free(db);
}

static void TestNegativeLength()
{
	cell db = Open(), q = Prepare(db, "SELECT 'abcdef'");
	Execute(q);
	int before = g_overruns;
	Invoke("SQL_ReadResult", {q, 0, B(1), Arg::raw({-1})});
	Invoke("SQL_FieldNumToName", {q, 0, B(1), -1});
	Invoke("SQL_GetQueryString", {q, B(1), -1});
	Invoke("SQL_GetAffinity", {B(1), -1});
	Invoke("SQL_QuoteString", {db, B(1), -1, "abcdef"});
	ok("a negative length does not write", g_overruns == before);
	Free(q);
	Free(db);
}

static void TestStaleHandle()
{
	cell db = Open(), first = Prepare(db, "SELECT 1");
	Free(first);
	cell second = Prepare(db, "SELECT 2");
	ok("a freed handle is refused", Invoke("SQL_FreeHandle", {first}).errors == 1);
	ok("the other query is still alive", Execute(second) == 1);
	Free(db);
}

static void TestDbiRows()
{
	cell sql = Invoke("dbi_connect", {g_host, g_user, g_password, g_name, B(64), 63}).ret;
	Call c = Invoke("dbi_query2", {sql, Arg::raw({1234}), "SELEC"});
	ok("dbi_query2 sets rows to -1 on failure", c.ret == -1 && c.num(0) == -1);
	Invoke("dbi_close", {Arg::raw({sql})});
}

static void TestTimeoutArgument()
{
	for (int timeout : { 0, -1 }) {
		cell tuple = Tuple(g_host, g_user, g_password, timeout), db = Connect(tuple, &g_lastError);
		ok("a timeout of " + std::to_string(timeout) + " means the default", db > 0);
		if (db > 0) Free(db);
		Free(tuple);
	}
}

static void TestUnknownCharset()
{
	cell tuple = Tuple();
	ok("an unknown charset on a tuple is refused", Invoke("SQL_SetCharset", {tuple, "utf9"}).ret == 0);
	eq("and the tuple still connects", ThreadOne(tuple, "SELECT 1"), "1");
	Free(tuple);
}

static void TestMapOtherUser()
{
	cell db = OpenPool(), bad = Tuple(g_host, g_user, "wrong"), good = Tuple();
	int badState = 1, goodState = 1;
	std::string goodError;
	ThreadQuery(bad, "SELECT 1", [&](const Event &e) { badState = e.state; });
	ThreadQuery(good, "INSERT INTO pool (v) VALUES (777)", [&](const Event &e) { goodState = e.state; goodError = e.error; });
	MapEnd();
	MapStart();
	ok("another account's wrong password does not drop a query on a map change", goodState == 0);
	db = Open();
	eq("the row is saved", One(db, "SELECT COUNT(*) FROM pool WHERE v = 777"), "1");
}

static void TestUserLimit()
{
	cell a = Tuple(g_host, "few", "secret", 5), b = Tuple(g_host, "few", "secret", 6), c = Tuple(g_host, "few", "secret", 7);
	eq("limit: plugin 1", ThreadOne(a, "SELECT 1"), "1");
	usleep(100000);
	eq("limit: plugin 2", ThreadOne(b, "SELECT 1"), "1");
	usleep(100000);
	eq("limit: plugin 3", ThreadOne(c, "SELECT 1"), "1");
	usleep(100000);
	std::string error;
	int code = 0;
	cell db = Connect(a, &error, &code);
	ok("limit: SQL_Connect", db > 0);
}

static void TestUserLimitOne()
{
	cell a = Tuple(g_host, "single", "secret", 5);
	for (int i = 0; i < 3; i++) eq("limit 1: query", ThreadOne(a, "SELECT 1"), "1");
	usleep(200000);
	std::string error;
	int code = 0;
	cell db = Connect(a, &error, &code);
	ok("limit 1: SQL_Connect after a threaded query", db > 0);
}

static void TestUserLimitMap()
{
	cell tuples[3];
	int states[3] = { 1, 1, 1 };
	for (int i = 0; i < 3; i++) tuples[i] = Tuple(g_host, "few", "secret", 5 + i);
	ThreadOne(tuples[0], "SELECT 1");
	ThreadOne(tuples[1], "SELECT 1");
	usleep(100000);
	for (int i : { 2, 0, 1 })
		ThreadQuery(tuples[i], "SELECT 1", [&states, i](const Event &e) { states[i] = e.state; printf("   plugin %d state %d %s\n", i + 1, e.state, e.error.c_str()); });
	MapEnd();
	MapStart();
	ok("limit 2: every plugin saves on a map change", !states[0] && !states[1] && !states[2]);
}

static void TestDroppedSession()
{
	static Proxy proxy;
	cell db = OpenPool(), tuple = Tuple("127.0.0.1:" + std::to_string(proxy.port), g_user, g_password, 2);
	eq("through the proxy", ThreadOne(tuple, "SELECT 1"), "1");
	usleep(1200000);
	proxy.freeze = true;
	usleep(200000);
	proxy.freeze = false;
	std::string r;
	double s = Seconds([&] { r = ThreadOne(tuple, "INSERT INTO pool (v) VALUES (55)"); });
	ok("a dead connection is found quickly (" + std::to_string(s) + " s)", s < 4);
	eq("a query survives a silently dropped idle connection", One(db, "SELECT COUNT(*) FROM pool WHERE v = 55"), "1");
	eq("the next one works", ThreadOne(tuple, "SELECT 2"), "2");
}

static void TestMapLocked()
{
	cell db = OpenPool(), slow = Tuple(g_host, g_user, g_password, 2);
	Run(db, "LOCK TABLES pool WRITE");
	int calls = 0;
	for (int i = 0; i < 4; i++)
		ThreadQuery(slow, "INSERT INTO pool (v) VALUES (5)", [&](const Event &e) { printf("   state %d code %d %s\n", e.state, e.errcode, e.error.c_str()); calls++; });
	double s = Seconds([] { g_module.pluginsUnloading(); });
	ok("locked table, 4 queries, limit 2 s: map change took " + std::to_string(s) + " s", calls == 4 && s < 5);
	Run(db, "UNLOCK TABLES");
	MapEnd();
	MapStart();
}

static void TestExitInMap()
{
	cell tuple = Tuple();
	ThreadOne(tuple, "SELECT 1");
	Free(tuple);
	alarm(10);
	exit(0);
}

static void TestNegativeSize()
{
	cell tuple = Tuple();
	g_publics["handler"] = [](const Event &) {};
	Call c = Invoke("SQL_ThreadQuery", {tuple, "handler", "SELECT 1", "", -1});
	ok("a negative data size raises a native error", c.ret == 0 && c.errors == 1);
	Free(tuple);
}

static void TestBigResult()
{
	cell tuple = Tuple();
	ThreadOne(tuple, "SELECT 1");
	int before = mallinfo().uordblks + mallinfo().hblkhd;
	int calls = 0;
	for (int i = 0; i < 10; i++)
		ThreadQuery(tuple, "SELECT 1, 2, REPEAT('x', 200) FROM information_schema.columns a, information_schema.columns b LIMIT 20000", [&](const Event &e) { calls += Invoke("SQL_NumResults", {e.query}).ret == 20000; });
	WaitFor([&] { return calls == 10; });
	ok("ten big results", calls == 10);
	MapEnd();
	MapStart();
	double mb = (mallinfo().uordblks + mallinfo().hblkhd - before) / 1048576.0;
	ok("big results are released, still held after a map change: " + std::to_string(mb) + " MB", mb < 1);
}

static void TestLargeData()
{
	cell tuple = Tuple();
	int cells = 0, room = g_amx.stp;
	std::vector<cell> data(4000, 7);
	ThreadQuery(tuple, "SELECT 1", [&](const Event &e) { cells = (int)e.data.size(); }, data);
	ok("data of 4000 cells", WaitFor([&] { return cells == 4000; }));
	g_amx.stp = 4096 * sizeof(cell);
	Call c = Invoke("SQL_ThreadQuery", {tuple, "handler", "SELECT 1", Arg::raw(data), 4000});
	ok("data larger than the plugin heap raises a native error", c.ret == 0 && c.errors == 1);
	g_amx.stp = room;
	Free(tuple);
}

static void TestMapChain()
{
	cell db = OpenPool(), tuple = Tuple();
	int calls = 0, errors = 0, state = 1;
	g_publics["second"] = [&](const Event &e) { state = e.state; };
	ThreadQuery(tuple, "SELECT 1", [&](const Event &) {
		errors = Invoke("SQL_ThreadQuery", {tuple, "second", "INSERT INTO pool (v) VALUES (321)", "", 0}).errors;
	});
	g_module.pluginsUnloading();
	ok("a query from a callback runs during a map change", errors == 0 && state == 0);
	eq("and saves its row", One(db, "SELECT COUNT(*) FROM pool WHERE v = 321"), "1");
	MapEnd();
	MapStart();

	tuple = Tuple();
	ThreadQuery(tuple, "SELECT 1", [&](const Event &) {
		calls++;
		Invoke("SQL_ThreadQuery", {tuple, "handler", "SELECT 1", "", 0});
	});
	MapEnd();
	MapStart();
	ok("an endless chain does not stop a map change (" + std::to_string(calls) + " queries)", calls > 0 && calls < 20);
}

struct Section {
	const char *name;
	void (*run)();
};

static const Section g_sections[] = {
	{ "connect", TestConnect },
	{ "query", TestQuery },
	{ "result sets", TestMulti },
	{ "statements without results", TestStatements },
	{ "unread result sets", TestUnread },
	{ "query after its database", TestOutlive },
	{ "quote", TestQuote },
	{ "charset", TestCharset },
	{ "threaded query", TestThread },
	{ "threaded query order", TestOrder },
	{ "new handle in a callback", TestCallbackHandle },
	{ "execute in a callback", TestCallbackExecute },
	{ "threaded statements", TestThreadStatements },
	{ "threaded result sets", TestThreadNextResult },
	{ "connection reuse", TestReuse },
	{ "open transaction", TestTransaction },
	{ "lost connection", TestLostConnection },
	{ "query over the limit", TestQueryLimit },
	{ "charset of a reused connection", TestPoolCharset },
	{ "init_connect", TestInitConnect },
	{ "idle connections", TestPoolLimit },
	{ "dbi", TestDbi },
	{ "empty second result set", TestEmptyNextSet },
	{ "statement without a result in the middle", TestMixedStatements },
	{ "error while reading rows", TestLateError },
	{ "reconnect", TestReconnect },
	{ "quote into a short buffer", TestQuoteCut },
	{ "dbi error before a query", TestDbiError },
	{ "memory", TestLeaks },
	{ "settings", TestSettings },
	{ "map change with a queue", TestMapChange },
	{ "map change with handles", TestMapHandles },
	{ "map change with a dead server", TestDeadServer },
	{ "many map changes", TestMapLoop },
	{ "forgotten query handle", TestForgottenQuery },
	{ "reconnect to a hostile server", TestHostileReconnect },
	{ "DNS failure", TestDnsFailure },
	{ "errors of later statements", TestLaterErrors },
	{ "second execute", TestReexecute },
	{ "driver result", TestDriverResult },
	{ "driver result without its database", TestDriverResultAlone },
	{ "driver without a QueryInfo", TestDriverNoInfo },
	{ "long queries", TestFormatLimit },
	{ "quote return value", TestQuoteReturn },
	{ "quote a long text", TestQuoteLong },
	{ "append quoted text", TestQuoteAppend },
	{ "quote cut in other modes", TestQuoteCutModes },
	{ "quote cut in gbk", TestGbkCut },
	{ "cut UTF-8 text", TestUtf8Cut },
	{ "large numbers", TestBigNumbers },
	{ "negative length", TestNegativeLength },
	{ "stale handle", TestStaleHandle },
	{ "dbi_query2 rows", TestDbiRows },
	{ "timeout argument", TestTimeoutArgument },
	{ "unknown charset", TestUnknownCharset },
	{ "map change after a wrong password", TestMapOtherUser },
	{ "user connection limit", TestUserLimit },
	{ "user limit of one connection", TestUserLimitOne },
	{ "user limit on a map change", TestUserLimitMap },
	{ "dropped idle connection", TestDroppedSession },
	{ "map change with a locked table", TestMapLocked },
	{ "map change with a chain of queries", TestMapChain },
	{ "negative data size", TestNegativeSize },
	{ "large data", TestLargeData },
	{ "big results", TestBigResult },
	{ "exit in the middle of a map", TestExitInMap },
};

static void RunSection(const char *module, const Section &section)
{
	printf("---- %s ----\n", section.name);
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		alarm(120);
		if (!MockInit(module)) {
			printf("cannot load the module\n");
			exit(1);
		}
		MapStart();
		section.run();
		MapEnd();
		exit(g_module.detach() == AMXX_OK ? 0 : 1);
	}

	int status = -1;
	if (pid > 0) waitpid(pid, &status, 0);
	std::string how = WIFSIGNALED(status) ? std::string(" (") + strsignal(WTERMSIG(status)) + ")" : "";
	ok(std::string(section.name) + " ends cleanly" + how, WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_host = Env("DB_HOST");
	g_user = Env("DB_USER");
	g_password = Env("DB_PASS");
	g_name = Env("DB_NAME");

	for (const Section &section : g_sections) RunSection(argc > 1 ? argv[1] : "", section);
	int total = g_pass + g_fail, failed = g_fail;
	printf("==== harness: %d passed, %d failed ====\n", g_pass, g_fail);

	if (argc > 2) {
		g_pass = g_fail = 0;
		printf("the same tests on the original module, failures do not stop the build\n");
		for (const Section &section : g_sections) RunSection(argv[2], section);
		printf("==== original module: %d passed, %d failed, %d not run after a crash ====\n", g_pass, g_fail, total - g_pass - g_fail);
	}
	return failed ? 1 : 0;
}
