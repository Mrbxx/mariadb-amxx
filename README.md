<p align="center">
  <img src="https://banly.eu/banly-18.png" alt="Banly" width="148">
</p>

<h1 align="center">mariadb-amxx</h1>

<p align="center">
  MariaDB Connector/C-based MySQL natives for AMX Mod X.
</p>

<div align="center">

**English** | [Polski](README.pl.md)

</div>

## Why does this module exist?

AMXX plugins talk to the database through the MySQL 5.5 client, which has not had a single fix since 2018. It can not log in to a default MySQL 8 account, can not encrypt the connection, sleeps 25 ms after every threaded query, and one misused native can take the whole server down. This module gives plugins a current MariaDB client and a query thread written from scratch instead.

You replace one file and the plugins keep working without recompiling. Every build runs the same tests on this module and on the original `mysql_amxx_i386.so`. The original fails more than one in five.

## Natives

| Area | Natives |
|---|---|
| Connection | `SQL_MakeDbTuple`, `SQL_Connect`, `SQL_SetCharset`, `SQL_FreeHandle` |
| Queries | `SQL_PrepareQuery`, `SQL_Execute`, `SQL_ThreadQuery`, `SQL_QueryError`, `SQL_GetQueryString` |
| Results | `SQL_NumResults`, `SQL_MoreResults`, `SQL_NextRow`, `SQL_Rewind`, `SQL_NextResultSet`, `SQL_ReadResult`, `SQL_IsNull` |
| Columns | `SQL_NumColumns`, `SQL_FieldNumToName`, `SQL_FieldNameToNum` |
| Writes | `SQL_AffectedRows`, `SQL_GetInsertId` |
| Escaping | `SQL_QuoteString`, `SQL_QuoteStringFmt` |
| Driver | `SQL_GetAffinity`, `SQL_SetAffinity` |
| Old DBI | `dbi_*` |

Prototypes and descriptions: `sqlx.inc` and `dbi.inc` from AMXX.

- `SQL_ThreadQuery` uses one connection for many queries and resets the session after each. Transactions, locks, variables and temporary tables do not carry over to the next query.
- A threaded query is never sent twice, not even after a lost connection.
- Pass long queries to `SQL_PrepareQuery` as `"%s"`. Text that has 4092 characters or more after formatting raises a native error.
- The archaic `dbi.inc` works too, preserved for posterity. If your plugin still uses it, it is probably older than some of the players on your server.

## What does it fix in mysql?

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx |
|---|---|---|
| Authentication | `mysql_native_password` | also `caching_sha2_password`, `ed25519` |
| Encryption | none | TLS 1.2, TLS 1.3 |
| Threaded connections | a new one for every query | one for many queries |
| Query that is too long | cut and executed, even without its `WHERE` | executed whole or a native error |
| `LOAD DATA LOCAL INFILE` | sends server files to the database | blocked |
| `SQL_Execute` on a threaded query | server crash | native error |
| Server shutdown after a threaded query without results | server crash | clean exit |
| Appending after a cut `SQL_QuoteString` | writes past the plugin array | correct length |
| Second `SQL_FreeHandle` on the same handle | can free a handle of another plugin | native error |
| Several callbacks in one frame | reverse order | order of sending |
| Memory | a leak on every `SQL_ThreadQuery` | no leak |

The full list of bugs and everything that works differently: [BUGS.md](BUGS.md).

## Settings

Optional, in `addons/amxmodx/configs/core.ini`.

| Key | Values | Default |
|---|---|---|
| `mysql_timeout` | seconds | `60` |
| `mysql_tls` | `off`, `auto`, `verify` | `off` |
| `mysql_tls_ca` | absolute path to a CA file for `verify` | system CAs |
| `mysql_charset` | connection charset | `latin1` |

- Over the internet use only `verify`. `auto` encrypts but does not check the certificate, and skips localhost.
- `latin1` stays the default because the `mysql` module wrote data that way. Any other charset breaks non-ASCII text in an existing database, in a new one set `utf8mb4`.

## Installation

Unpack the release package into `cstrike/`. It overwrites `mysql_amxx_i386.so`, so keep a copy. Requires AMXX 1.10 on Linux with glibc 2.28 or newer. `mariadb_test.amxx` checks the module on a live server, `mariadb_bench.amxx` measures it.

Tested on MySQL 5.6, 5.7, 8.4, 9 and MariaDB 10.2, 10.5, 12.3.

## Performance

`mariadb_bench` on ReHLDS 3.15 / AMXX 1.10.0.5488 at 1000 FPS, MariaDB 12.3, Docker pinned to one thread of an i7-7700K, median of three runs. Time from Pawn.

| Native | mysql (AMXX 1.10.0.5488) | mariadb-amxx |
|---|---|---|
| `SQL_ThreadQuery`, 1000 at once | 25.4 s | 0.10 s |
| `SQL_ThreadQuery`, 1000 at once, remote database | 26.7 s | 0.75 s |
| `SQL_ThreadQuery`, one after another | 25.5 ms | 1.1 ms |
| `SQL_Connect` | 0.21 ms | 0.24 ms |
| `SQL_Connect` with TLS | none | 5.8 ms |
| `SQL_Execute` and reading 100 rows | 0.19 ms | 0.19 ms |
| `SQL_Execute` (`SELECT 1`) | 28 µs | 29 µs |
| `SQL_ReadResult`, `SQL_IsNull`, `SQL_FieldNameToNum` | 0.11 to 0.29 µs | 0.12 to 0.32 µs |

Callbacks run once per frame, so 1.1 ms is one server frame. At 20 queries per second the module does not affect FPS. Method, setup and full results: [BENCHMARK.md](BENCHMARK.md).

## Building

```bash
./build.sh
```

Docker buildx, reproducible. Runs tests on a real MariaDB server, a fuzzer and checks of the stripped `.so`.

## License

[GPL-3.0-or-later](LICENSE). Based on the `mysql` module from [AMXX](https://github.com/alliedmodders/amxmodx). The module statically links [MariaDB Connector/C](https://github.com/mariadb-corporation/mariadb-connector-c), licensed under [LGPL-2.1](https://github.com/mariadb-corporation/mariadb-connector-c/blob/3.4/COPYING.LIB), modified in [module.Dockerfile](module.Dockerfile), and [OpenSSL](https://github.com/openssl/openssl), licensed under [Apache-2.0](https://github.com/openssl/openssl/blob/master/LICENSE.txt).
