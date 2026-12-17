<h1 align="center">mariadb-amxx: bugs of mysql and differences</h1>

<div align="center">

**English** | [Polski](BUGS.pl.md)

</div>

Bugs of the original `mysql` module and what works differently in mariadb-amxx. I reproduced every bug on `mysql_amxx_i386.so` from AMXX 1.10.0.5488. The tests are in [`test/harness.cpp`](test/harness.cpp), and every build runs them on both modules.

## Crashes and memory

| Case | mysql | mariadb-amxx |
|---|---|---|
| `SQL_Execute` on a threaded query | server crash | native error |
| Server shutdown after a threaded query without results | server crash | clean exit |
| Negative `dataSize` in `SQL_ThreadQuery` | server crash | native error |
| `SQL_Execute` after freeing the database | reads freed memory | query error |
| `SQL_NextResultSet` when the next result is empty | `SQL_MoreResults` points at a freed row | no rows |
| Second `SQL_FreeHandle` on the same handle | can free a handle of another plugin | native error |
| Every `SQL_ThreadQuery` | forward leak | no leak |
| Failed connection | memory leak | no leak |
| Failed `dbi_query`, `SQL_SetCharset` on a tuple | memory leak | no leak |
| Large result of a threaded query | memory held until the server shuts down | released after the callback |

## Queries and results

| Case | mysql | mariadb-amxx |
|---|---|---|
| Query longer than 4095 characters, threaded 16383 | cut and executed, even without its `WHERE` | executed whole or a native error |
| Several callbacks in one frame | reverse order | order of sending |
| `SQL_ThreadQuery` without data | callback gets the data of the previous query | empty data |
| New handle created in a callback after freeing the query | gone after the callback | stays |
| Several statements without results in one query | `Commands out of sync` | works |
| `SELECT; SET; SELECT` in one query | `Commands out of sync` in the next one | works |
| Second `SQL_Execute` of a query with several results | loses the later results | all results |
| Error in the second statement of a query | reports success | reports the error |
| Database error while reading rows | empty error text | full error text |

## Text and numbers

| Case | mysql | mariadb-amxx |
|---|---|---|
| `SQL_QuoteString` into a buffer that is too small | `\'` cut to a lone `\` | cut before `\'` |
| Length returned by `SQL_QuoteString` after a cut | from before the cut, so appending writes past the array | length of the text in the buffer |
| UTF-8 text longer than the buffer | cut in the middle of a character, the database refuses the write | cut between characters |
| Number from 2147483648 to 4294967295 | always 2147483647 | negative, with the same bits as in `SQL_GetInsertId` |

## Map change

| Case | mysql | mariadb-amxx |
|---|---|---|
| Handles and connections that plugins did not free | stay open | released |
| The database does not respond | a timeout for every queued query | one timeout for the whole queue |
| `SQL_ThreadQuery` from a callback | refused | executed |

## What works differently

- `SQL_PrepareQuery` raises a native error when the formatted text has 4092 characters or more. AMXX cuts formatted text at 4095 characters and the module can not get the rest back. Pass a finished query as `"%s"` and there is no limit.
- On a map change the server waits for the queue no longer than `mysql_timeout`, plus the query that is already running. The others get error `2013` in their callback.
- An idle threaded connection closes after 5 s, on a map change and when the database refuses a new connection because of a limit.
- MySQL older than 5.7, MariaDB older than 10.2 and servers with `init_connect` get a new connection for every threaded query.
- When the database refuses a connection, the error code is `2002`. The `mysql` module returned `2003`.
- `LOAD DATA LOCAL INFILE` does not work. In `mysql` it was enabled, so the database could ask for any file the game server can read, for example `sql.cfg` with the password. Load data from a file with plain `INSERT`.
- A database user with a password in the format from before MySQL 4.1 can not log in.
- When one query has several `SELECT` statements, read all results with `SQL_NextResultSet` before running another query on the same connection. Otherwise the later results are lost. A plain `SELECT` is not affected.

  ```pawn
  Stats_Load(Handle:db){
  	new Handle:q = SQL_PrepareQuery(db, "SELECT COUNT(*) FROM players; SELECT COUNT(*) FROM bans");
  	if(!SQL_Execute(q)){
  		SQL_FreeHandle(q);
  		return;
  	}
  	new players = SQL_ReadResult(q, 0), bans;
  	if(SQL_NextResultSet(q)) bans = SQL_ReadResult(q, 0);
  	SQL_FreeHandle(q);
  	q = SQL_PrepareQuery(db, "INSERT INTO stats (players, bans) VALUES (%d, %d)", players, bans);
  	SQL_Execute(q);
  	SQL_FreeHandle(q);
  }
  ```

  If the `INSERT` ran before `SQL_NextResultSet`, the number of bans would be lost and `bans` would stay 0. A `SQL_ThreadQuery` callback gets only the first result, the same as in `mysql`, so send every `SELECT` separately there.

One thing is the same in both modules and easy to trip over. After a lost connection `SQL_Execute` reconnects, but session variables, temporary tables and an open transaction are gone. Set the charset with `SQL_SetCharset`, because `SET NAMES` is lost too.

## Fixes in MariaDB Connector/C

[`module.Dockerfile`](module.Dockerfile) changes two lines in Connector/C 3.4.12:

- `mariadb_reconnect` used the error text from the server as a `printf` format, so a malicious database could crash the server. MariaDB fixed it in [CONC-882](https://github.com/mariadb-corporation/mariadb-connector-c/commit/711fa833eaccc154a62bc532f9e10376d0912844), but has not released a version with that fix yet.
- During a temporary DNS failure the client repeated the lookup until `mysql_timeout` ran out, and `SQL_Connect` blocked the server for that time. Now it returns an error at once.
