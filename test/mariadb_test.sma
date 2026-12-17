#include <amxmodx>
#include <sqlx>
#pragma semicolon 1

#define PLUGIN  "MariaDB Test"
#define VERSION "0.0.1"
#define AUTHOR  "Boziak."

new Handle:g_hTuple, g_iPass, g_iFail, g_iOrder, g_iLeft;

public plugin_init(){
	register_plugin(PLUGIN, VERSION, AUTHOR);
	set_task(1.0, "Test_Start");
}

Test_Ok(const name[], cond){
	if(cond) g_iPass++;
	else{ g_iFail++; server_print("[FAIL] %s", name); }
}

Test_Done(){
	server_print("==== mariadb_test: %d passed, %d failed ====", g_iPass, g_iFail);
}

public Test_Start(){
	new error[256], code;
	g_hTuple = SQL_MakeStdTuple();
	new Handle:db = SQL_Connect(g_hTuple, code, error, charsmax(error));
	Test_Ok("connect", db != Empty_Handle);
	if(db == Empty_Handle){
		server_print("[%d] %s", code, error);
		Test_Done();
		return;
	}
	Test_Query(db);
	Test_Quote(db);
	SQL_FreeHandle(db);
	Test_Thread();
}

Test_Query(Handle:db){
	new Handle:q = SQL_PrepareQuery(db, "SELECT %d AS a, '%s' AS b, 1.5 AS c, NULL AS d", 42, "text"), str[16], Float:num;
	Test_Ok("execute", SQL_Execute(q));
	Test_Ok("counts", SQL_NumResults(q) == 1 && SQL_NumColumns(q) == 4);
	Test_Ok("int", SQL_ReadResult(q, 0) == 42);
	SQL_ReadResult(q, SQL_FieldNameToNum(q, "b"), str, charsmax(str));
	Test_Ok("string", equal(str, "text"));
	SQL_ReadResult(q, 2, num);
	Test_Ok("float", num == 1.5);
	Test_Ok("null", SQL_IsNull(q, 3) == 1);
	SQL_NextRow(q);
	Test_Ok("end", !SQL_MoreResults(q));
	SQL_FreeHandle(q);
	q = SQL_PrepareQuery(db, "SELEC");
	Test_Ok("syntax error", !SQL_Execute(q) && SQL_QueryError(q, str, charsmax(str)) == 1064);
	SQL_FreeHandle(q);
	q = SQL_PrepareQuery(db, "SELECT VERSION(), @@character_set_client");
	if(SQL_Execute(q)){
		new version[64];
		SQL_ReadResult(q, 0, version, charsmax(version));
		SQL_ReadResult(q, 1, str, charsmax(str));
		server_print("server %s, charset %s", version, str);
	}
	SQL_FreeHandle(q);
}

Test_Quote(Handle:db){
	new quoted[64], str[32];
	SQL_QuoteString(db, quoted, charsmax(quoted), "O'Reilly \ ^"x^"");
	new Handle:q = SQL_PrepareQuery(db, "SELECT '%s'", quoted);
	SQL_Execute(q);
	SQL_ReadResult(q, 0, str, charsmax(str));
	Test_Ok("quote", equal(str, "O'Reilly \ ^"x^""));
	SQL_FreeHandle(q);
}

Test_Thread(){
	new query[32], data[2];
	g_iLeft = 21;
	for(new i = 0; i < 20; i++){
		data[0] = i;
		data[1] = i * i;
		formatex(query, charsmax(query), "SELECT %d", i);
		SQL_ThreadQuery(g_hTuple, "Thread_Row", query, data, sizeof(data));
	}
	SQL_ThreadQuery(g_hTuple, "Thread_Error", "SELEC");
}

public Thread_Row(status, Handle:q, error[], code, data[], size, Float:time){
	Test_Ok("thread state", status == TQUERY_SUCCESS);
	Test_Ok("thread data", size == 2 && data[1] == data[0] * data[0]);
	Test_Ok("thread order", data[0] == g_iOrder++);
	Test_Ok("thread result", SQL_ReadResult(q, 0) == data[0]);
	Thread_Next();
}

public Thread_Error(status, Handle:q, error[], code, data[], size, Float:time){
	Test_Ok("thread error", status == TQUERY_QUERY_FAILED && code == 1064 && error[0] != EOS);
	Thread_Next();
}

Thread_Next(){
	if(--g_iLeft) return;
	SQL_FreeHandle(g_hTuple);
	Test_Done();
}
