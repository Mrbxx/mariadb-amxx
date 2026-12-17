#include "amx_mock.h"

#include <cstdint>

struct Rng {
	uint64_t s;
	uint64_t next()
	{
		uint64_t z = (s += 0x9E3779B97F4A7C15ULL);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}
	int range(int lo, int hi) { return lo + (int)(next() % (uint64_t)(hi - lo + 1)); }
	bool chance(int percent) { return range(1, 100) <= percent; }
	template <class T> const T &pick(const std::vector<T> &v) { return v[range(0, (int)v.size() - 1)]; }
	std::string text(int max, int lo = 1, int hi = 255)
	{
		std::string t(range(0, max), 0);
		for (char &ch : t) ch = (char)range(lo, hi);
		return t;
	}
};

static int g_violations = 0, g_targets = 0;
static long g_runs = 0;
static uint64_t g_seed = 1;
static int g_iters = 1000;

static bool Check(bool cond, const char *target, int run, const std::string &what)
{
	if (cond) return true;
	g_violations++;
	printf("[VIOLATION] %s run %d: %s (last module error: %s)\n", target, run, what.c_str(), g_lastError.c_str());
	return false;
}

static void Target(const char *name, const std::function<void(Rng &, int)> &body)
{
	Rng r = { g_seed ^ (0x1000193ULL * ++g_targets) };
	int before = g_violations;
	for (int i = 1; i <= g_iters; ++i) { body(r, i); g_runs++; }
	printf("[FUZZ] %-40s %6d runs, %d violations\n", name, g_iters, g_violations - before);
}

static cell Tuple()
{
	return Invoke("SQL_MakeDbTuple", {getenv("DB_HOST"), getenv("DB_USER"), getenv("DB_PASS"), getenv("DB_NAME"), 5}).ret;
}

static cell Connect(cell tuple) { return Invoke("SQL_Connect", {tuple, B(1), B(256), 255}).ret; }
static void Free(cell handle) { Invoke("SQL_FreeHandle", {handle}); }

static const std::vector<std::string> g_queries = {
	"SELECT 1", "SELECT 1, NULL, 'x' UNION SELECT 2, 'y', NULL", "SELECT 1; SELECT 2, 3; SELECT 4", "SET @a = 1", "SET @a = 1; SELECT @a; SET @a = 2",
	"SELECT 1 FROM DUAL WHERE 0", "SELEC", "", ";", "SELECT 1; SELEC", "SELECT REPEAT('a', 20000)", "INSERT INTO f (v) VALUES (1)", "DO 1",
	"SELECT * FROM missing", "SELECT -1e30, 99999999999999999999, '12abc'",
};

static void Walk(Rng &r, cell query)
{
	for (int k = r.range(0, 12); k > 0; --k) {
		int column = r.range(-2, 4);
		switch (r.range(0, 11)) {
			case 0: Invoke("SQL_ReadResult", {query, column}); break;
			case 1: Invoke("SQL_ReadResult", {query, column, B(1)}); break;
			case 2: { int max = r.range(-2, 300); Invoke("SQL_ReadResult", {query, column, B(std::max(max, 0) + 1), Arg::raw({max})}); break; }
			case 3: Invoke("SQL_NextRow", {query}); break;
			case 4: Invoke("SQL_IsNull", {query, column}); break;
			case 5: Invoke("SQL_Rewind", {query}); break;
			case 6: Invoke("SQL_NextResultSet", {query}); break;
			case 7: Invoke("SQL_FieldNumToName", {query, column, B(17), 16}); break;
			case 8: Invoke("SQL_FieldNameToNum", {query, r.text(8)}); break;
			case 9: Invoke("SQL_QueryError", {query, B(33), 32}); break;
			case 10: Invoke("SQL_GetQueryString", {query, B(33), 32}); break;
			default:
				Invoke("SQL_NumResults", {query});
				Invoke("SQL_NumColumns", {query});
				Invoke("SQL_MoreResults", {query});
				Invoke("SQL_AffectedRows", {query});
				Invoke("SQL_GetInsertId", {query});
		}
	}
}

int main(int argc, char **argv)
{
	g_seed = argc > 1 ? strtoull(argv[1], nullptr, 10) : 1;
	g_iters = argc > 2 ? atoi(argv[2]) : 1000;
	if (!MockInit("")) { printf("cannot load the module\n"); return 1; }
	printf("fuzz seed %llu, %d runs per target\n", (unsigned long long)g_seed, g_iters);
	MapStart();

	cell tuple = Tuple(), db = Connect(tuple);
	if (!db) { printf("no database\n"); return 1; }
	for (const char *sql : { "DROP TABLE IF EXISTS f", "CREATE TABLE f (id INT AUTO_INCREMENT PRIMARY KEY, v INT)" }) {
		cell q = Invoke("SQL_PrepareQuery", {db, sql}).ret;
		Invoke("SQL_Execute", {q});
		Free(q);
	}

	Target("quoting round trip", [&](Rng &r, int run) {
		std::string text = r.chance(50) ? r.text(400) : r.text(400, 1, 127);
		Call c = Invoke("SQL_QuoteString", {r.chance(50) ? db : 0, B(1024), 1023, text});
		if (!Check(c.guardsOk && c.ret == (cell)c.out(0).size(), "quoting", run, "bad length or overrun")) return;
		cell q = Invoke("SQL_PrepareQuery", {db, "SELECT '" + c.out(0) + "'"}).ret;
		Check(Invoke("SQL_Execute", {q}).ret == 1, "quoting", run, "quoted text breaks the query");
		Check(Invoke("SQL_ReadResult", {q, 0, B(512), Arg::raw({511})}).out(0) == text, "quoting", run, "text changed");
		Free(q);
	});

	Target("quoting into small buffers", [&](Rng &r, int run) {
		int max = r.range(-2, 64);
		Call c = Invoke(r.chance(50) ? "SQL_QuoteString" : "SQL_QuoteStringFmt", {r.chance(50) ? db : 0, B(std::max(max, 0) + 1), max, r.text(5000)});
		Check(c.guardsOk, "small buffer", run, "output buffer overrun");
	});

	std::vector<cell> dbs, queries, tuples;
	Target("random handle operations", [&](Rng &r, int run) {
		switch (r.range(0, 9)) {
			case 0: if (tuples.size() < 8) tuples.push_back(Tuple()); break;
			case 1: if (dbs.size() < 4) dbs.push_back(Connect(tuple)); break;
			case 2: if (!dbs.empty()) { size_t i = r.range(0, (int)dbs.size() - 1); Free(dbs[i]); dbs.erase(dbs.begin() + i); } break;
			case 3: if (!tuples.empty()) { Free(tuples.back()); tuples.pop_back(); } break;
			case 4: if (!queries.empty()) { size_t i = r.range(0, (int)queries.size() - 1); Free(queries[i]); queries.erase(queries.begin() + i); } break;
			case 5: case 6: if (!dbs.empty() && queries.size() < 16) queries.push_back(Invoke("SQL_PrepareQuery", {r.pick(dbs), r.pick(g_queries)}).ret); break;
			case 7: if (!queries.empty()) Invoke("SQL_Execute", {r.pick(queries)}); break;
			default: if (!queries.empty()) Walk(r, r.pick(queries));
		}
	});
	for (cell h : queries) Free(h);
	for (cell h : dbs) Free(h);
	for (cell h : tuples) Free(h);

	Target("wrong handles and argument counts", [&](Rng &r, int run) {
		auto it = g_natives.begin();
		std::advance(it, r.range(0, (int)g_natives.size() - 1));
		std::vector<Arg> args;
		int count = r.range(0, 1);
		if (count) args.push_back(r.range(100000, 2000000));
		if (count && (it->first == "dbi_type" || it->first == "SQL_SetAffinity" || it->first == "dbi_close" || it->first == "dbi_free_result" || it->first == "dbi_connect"))
			return;
		if (it->first == "dbi_nextrow" && !count) return;
		int before = g_errors;
		InvokeV(it->first.c_str(), args);
		Check(g_errors == before + 1, it->first.c_str(), run, "a wrong call must raise exactly one native error");
	});

	long queued = 0, finished = 0;
	Rng callback = { g_seed };
	Target("threaded queries and map changes", [&](Rng &r, int run) {
		g_publics["handler"] = [&, run](const Event &e) {
			finished++;
			Check(e.state <= 0 && e.state >= -2, "thread", run, "bad state");
			Check(e.data.empty() || e.data[0] == (cell)e.data.size(), "thread", run, "wrong data");
			Walk(callback, e.query);
			if (callback.chance(20)) Free(e.query);
			if (callback.chance(5)) Free(Tuple());
		};
		std::vector<cell> data(r.range(0, 5));
		if (!data.empty()) data[0] = (cell)data.size();
		queued += Invoke("SQL_ThreadQuery", {tuple, "handler", r.pick(g_queries), Arg::raw(data), (int)data.size()}).ret;
		if (r.chance(30)) Frame();
		if (r.chance(2)) {
			MapEnd();
			Check(queued == finished, "thread", run, "a map change lost a query");
			MapStart();
			tuple = Tuple();
		}
	});
	MapEnd();
	Check(g_overruns == 0, "all targets", g_iters, "output buffer overrun");
	Check(queued == finished, "thread", g_iters, "lost queries: " + std::to_string(queued - finished));
	Check(g_forwards.empty(), "thread", g_iters, "leaked forwards");
	g_module.detach();

	printf("==== mariadb fuzz summary: %d targets, %ld runs, %d violations ====\n", g_targets, g_runs, g_violations);
	return g_violations ? 1 : 0;
}
