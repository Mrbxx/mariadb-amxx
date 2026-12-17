#include <amxmodx>
#include <fakemeta>
#include <sqlx>

#pragma semicolon 1
#pragma dynamic 65536

#define PLUGIN  "mariadb_bench"
#define VERSION "1.0"
#define AUTHOR  "Boziak."

#define MIN_SECONDS 0.25
#define MAX_ITERS   0x4000000
#define CHAIN       200
#define BURST       1000
#define LOAD_SECONDS 10
#define LOAD_PERIOD  0.05
#define TASK_LOAD    1

enum {
	B_BASELINE, B_QUOTE, B_QUOTE_DB, B_TUPLE, B_PREPARE, B_READ_INT, B_READ_FLOAT, B_READ_STRING, B_IS_NULL, B_FIELD_NUM,
	B_SELECT_1, B_SELECT_100, B_INSERT, B_CONNECT, B_COUNT
};

new const g_szNames[B_COUNT][] = {
	"loop overhead", "SQL_QuoteString (32 B, no connection)", "SQL_QuoteString (32 B)", "SQL_MakeDbTuple + SQL_FreeHandle",
	"SQL_PrepareQuery + SQL_FreeHandle", "SQL_ReadResult (int)", "SQL_ReadResult (float)", "SQL_ReadResult (string, 32 B)",
	"SQL_IsNull", "SQL_FieldNameToNum", "SQL_Execute (SELECT 1)", "SQL_Execute + read (100 rows)", "SQL_Execute (INSERT)",
	"SQL_Connect + SQL_FreeHandle"
};

new Handle:g_hTuple, Handle:g_hDb, Handle:g_hRow, Handle:g_hOne, Handle:g_hRows, Handle:g_hInsert;
new g_iFrames, g_iCpu, Float:g_fLast, Float:g_fLongest, Float:g_fWindow, bool:g_bMeasure;
new g_szName[33], g_szOut[128], g_iFailed, g_iLeft, Float:g_fStart, Float:g_fQueued;

public plugin_init(){
	register_plugin(PLUGIN, VERSION, AUTHOR);
	register_forward(FM_StartFrame, "Bench_Frame");
	set_task(3.0, "Bench_Run");
}

bool:Bench_Exec(const sql[]){
	new Handle:q = SQL_PrepareQuery(g_hDb, "%s", sql), bool:done = bool:SQL_Execute(q);
	if(!done){
		SQL_QueryError(q, g_szOut, charsmax(g_szOut));
		server_print("[bench] %s", g_szOut);
	}
	SQL_FreeHandle(q);
	return done;
}

bool:Bench_Prepare(){
	new code;
	for(new i = 0; i < 32; i++) g_szName[i] = i % 8 == 7 ? '^'' : 'a' + (i % 26);
	g_hTuple = SQL_MakeStdTuple();
	g_hDb = SQL_Connect(g_hTuple, code, g_szOut, charsmax(g_szOut));
	if(g_hDb == Empty_Handle){
		server_print("[bench] connect failed [%d] %s", code, g_szOut);
		return false;
	}
	if(!Bench_Exec("DROP TABLE IF EXISTS bench") || !Bench_Exec("CREATE TABLE bench (id INT AUTO_INCREMENT PRIMARY KEY, name VARCHAR(32), score FLOAT) ENGINE=MEMORY")) return false;
	for(new i = 0; i < 100; i++) if(!Bench_Exec("INSERT INTO bench (name, score) VALUES ('abcdefghijklmnopqrstuvwxyz012345', 1.5)")) return false;
	if(!Bench_Exec("DROP TABLE IF EXISTS bench_write") || !Bench_Exec("CREATE TABLE bench_write (id INT PRIMARY KEY, name VARCHAR(32)) ENGINE=MEMORY")) return false;
	g_hRow = SQL_PrepareQuery(g_hDb, "SELECT 42 AS a, 1.5 AS b, 'abcdefghijklmnopqrstuvwxyz012345' AS c, NULL AS d");
	SQL_Execute(g_hRow);
	g_hOne = SQL_PrepareQuery(g_hDb, "SELECT 1");
	g_hRows = SQL_PrepareQuery(g_hDb, "SELECT id, name, score FROM bench LIMIT 100");
	g_hInsert = SQL_PrepareQuery(g_hDb, "REPLACE INTO bench_write (id, name) VALUES (1, 'abc')");
	return true;
}

Bench_Cleanup(){
	SQL_FreeHandle(g_hRow);
	SQL_FreeHandle(g_hOne);
	SQL_FreeHandle(g_hRows);
	SQL_FreeHandle(g_hInsert);
	SQL_FreeHandle(g_hDb);
}

bool:Bench_Call(b){
	switch(b){
		case B_BASELINE: return true;
		case B_QUOTE: return SQL_QuoteString(Empty_Handle, g_szOut, charsmax(g_szOut), g_szName) == 36;
		case B_QUOTE_DB: return SQL_QuoteString(g_hDb, g_szOut, charsmax(g_szOut), g_szName) == 36;
		case B_TUPLE: return bool:SQL_FreeHandle(SQL_MakeDbTuple("127.0.0.1", "user", "pass", "db"));
		case B_PREPARE: return bool:SQL_FreeHandle(SQL_PrepareQuery(g_hDb, "SELECT 1"));
		case B_READ_INT: return SQL_ReadResult(g_hRow, 0) == 42;
		case B_READ_FLOAT: { new Float:num; SQL_ReadResult(g_hRow, 1, num); return num == 1.5; }
		case B_READ_STRING: { SQL_ReadResult(g_hRow, 2, g_szOut, charsmax(g_szOut)); return g_szOut[31] == '5'; }
		case B_IS_NULL: return bool:SQL_IsNull(g_hRow, 3);
		case B_FIELD_NUM: return SQL_FieldNameToNum(g_hRow, "d") == 3;
		case B_SELECT_1: return SQL_Execute(g_hOne) && SQL_ReadResult(g_hOne, 0) == 1;
		case B_SELECT_100: return Bench_ReadRows() == 100;
		case B_INSERT: return bool:SQL_Execute(g_hInsert);
		case B_CONNECT: {
			new code, Handle:db = SQL_Connect(g_hTuple, code, g_szOut, charsmax(g_szOut));
			return db != Empty_Handle && SQL_FreeHandle(db);
		}
	}
	return false;
}

Bench_ReadRows(){
	new rows, Float:score;
	if(!SQL_Execute(g_hRows)) return 0;
	for(; SQL_MoreResults(g_hRows); SQL_NextRow(g_hRows)){
		if(!SQL_ReadResult(g_hRows, 0)) return 0;
		SQL_ReadResult(g_hRows, 1, g_szOut, charsmax(g_szOut));
		SQL_ReadResult(g_hRows, 2, score);
		rows++;
	}
	return rows;
}

Float:Bench_Now() return Float:engfunc(EngFunc_Time);

public Bench_Frame(){
	if(!g_bMeasure) return FMRES_IGNORED;
	new Float:now = Bench_Now();
	if(now - g_fLast > g_fLongest) g_fLongest = now - g_fLast;
	g_fLast = now;
	g_iFrames++;
	return FMRES_IGNORED;
}

Bench_Cpu(){
	new file = fopen("../../../proc/self/stat", "rt"), line[512], part[32], ticks;
	if(!file) return -1;
	fgets(file, line, charsmax(line));
	fclose(file);
	for(new i = 1; i <= 15; i++){
		argbreak(line, part, charsmax(part), line, charsmax(line));
		if(i >= 14) ticks += str_to_num(part);
	}
	return ticks * 10;
}

Window_Open(){
	g_iFrames = 0;
	g_fLongest = 0.0;
	g_iCpu = Bench_Cpu();
	g_fWindow = g_fLast = Bench_Now();
	g_bMeasure = true;
}

Window_Close(const name[]){
	new Float:now = Bench_Now(), Float:elapsed = now - g_fWindow, cpu = Bench_Cpu() - g_iCpu;
	if(now - g_fLast > g_fLongest) g_fLongest = now - g_fLast;
	g_bMeasure = false;
	server_print("[load] %s|%.1f FPS|longest frame %.2f ms|CPU %.1f%%|%d ms of CPU in %.3f s", name, float(g_iFrames) / elapsed,
		g_fLongest * 1000.0, float(cpu) / elapsed / 10.0, cpu, elapsed);
}

public Bench_Run(){
	if(!Bench_Prepare()){
		server_print("[bench] mariadb_bench done, 1 failed");
		return;
	}
	server_print("[bench] mariadb_bench start");
	for(new b = 0; b < B_COUNT; b++){
		if(!Bench_Call(b)){
			server_print("[bench] %s|FAILED", g_szNames[b]);
			g_iFailed++;
			continue;
		}
		new iters = 1, Float:elapsed, Float:start;
		for(;;){
			start = Bench_Now();
			for(new i = 0; i < iters; i++) Bench_Call(b);
			elapsed = Bench_Now() - start;
			if(elapsed >= MIN_SECONDS || iters >= MAX_ITERS) break;
			iters *= 2;
		}
		server_print("[bench] %s|%.2f|%d|", g_szNames[b], elapsed * 1000000.0 / float(iters), iters);
	}
	Bench_Cleanup();
	set_task(2.0, "Bench_Idle");
}

public Bench_Idle(){
	Window_Open();
	set_task(float(LOAD_SECONDS), "Bench_Load");
}

public Bench_Load(){
	Window_Close("idle");
	Window_Open();
	set_task(LOAD_PERIOD, "Load_Query", TASK_LOAD, _, _, "b");
	set_task(float(LOAD_SECONDS), "Load_End");
}

public Load_Query() SQL_ThreadQuery(g_hTuple, "Load_Done", "SELECT 1");

public Load_Done(status, Handle:q, error[], code, data[], size, Float:time){
	if(status != TQUERY_SUCCESS || SQL_ReadResult(q, 0) != 1) g_iFailed++;
}

public Load_End(){
	remove_task(TASK_LOAD);
	Window_Close("20 queries per second");
	set_task(2.0, "Bench_Chain");
}

public Bench_Chain(){
	g_iLeft = CHAIN;
	g_fStart = Bench_Now();
	SQL_ThreadQuery(g_hTuple, "Chain_Done", "SELECT 1");
}

public Chain_Done(status, Handle:q, error[], code, data[], size, Float:time){
	if(status != TQUERY_SUCCESS || SQL_ReadResult(q, 0) != 1) g_iFailed++;
	if(--g_iLeft){
		SQL_ThreadQuery(g_hTuple, "Chain_Done", "SELECT 1");
		return;
	}
	server_print("[bench] SQL_ThreadQuery one after another|%.2f|%d|", (Bench_Now() - g_fStart) * 1000000.0 / float(CHAIN), CHAIN);
	set_task(1.0, "Bench_Burst");
}

public Bench_Burst(){
	g_iLeft = BURST;
	Window_Open();
	g_fStart = Bench_Now();
	for(new i = 0; i < BURST; i++) SQL_ThreadQuery(g_hTuple, "Burst_Done", "SELECT 1");
	g_fQueued = Bench_Now() - g_fStart;
}

public Burst_Done(status, Handle:q, error[], code, data[], size, Float:time){
	if(status != TQUERY_SUCCESS || SQL_ReadResult(q, 0) != 1) g_iFailed++;
	if(--g_iLeft) return;
	Window_Close("1000 queries at once");
	server_print("[bench] SQL_ThreadQuery call|%.2f|%d|", g_fQueued * 1000000.0 / float(BURST), BURST);
	server_print("[bench] SQL_ThreadQuery %d at once|%.2f|%d|", BURST, (Bench_Now() - g_fStart) * 1000000.0 / float(BURST), BURST);
	SQL_FreeHandle(g_hTuple);
	server_print("[bench] mariadb_bench done, %d failed", g_iFailed);
}
