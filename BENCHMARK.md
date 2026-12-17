<h1 align="center">mariadb-amxx benchmark</h1>

<div align="center">

**English** | [Polski](BENCHMARK.pl.md)

</div>

How the numbers in the README were measured, on what, and how to repeat it.

## Method

The benchmark is a plugin, [`test/mariadb_bench.sma`](test/mariadb_bench.sma), so it measures the module the way plugins use it: Pawn calling a native through AMXX on a running HLDS. The same `.amxx` ran on the original `mysql_amxx_i386.so` and on mariadb-amxx.

**Clock.** `engfunc(EngFunc_Time)`. On ReHLDS it returns `Sys_FloatTime()`, which reads `clock_gettime(CLOCK_MONOTONIC)` on every call. It is wall time, so it includes waiting for the database.

**Validation.** Before timing, every native is called once and its result is checked, for example the value read from a column or the number of rows. A native that fails prints `FAILED` and is not timed. Every threaded query is checked in its callback.

**Timing.** For each native the plugin runs a batch of 1 call, then 2, 4, 8 and so on, until one batch takes at least 0.25 s. Only that last batch counts. The same loop with an empty case is reported as `loop overhead`. It takes 0.04 µs and is not subtracted.

**Threaded queries.** Three numbers, all with `SELECT 1`:

- *one after another*: 200 queries, each sent from the callback of the previous one. The module runs callbacks once per server frame, so the result can not be lower than one frame, about 1.1 ms in this setup.
- *the call itself*: how long `SQL_ThreadQuery` blocks the server, from 1000 calls.
- *1000 at once*: from the first call to the last callback.

**FPS and CPU.** The plugin counts frames in `FM_StartFrame` and reads the CPU time from `/proc/self/stat`: for 10 s idle, for 10 s with a query every 50 ms, and during the queue of 1000 queries. The CPU time has a resolution of 10 ms, so for the short queue the percentage is approximate.

**Tables.** `MEMORY` tables, so the disk of the database does not matter.

**Runs.** Three server starts for each of six variants, in turns: `mysql` from AMXX, mariadb-amxx, and mariadb-amxx with `mysql_tls auto`, each with a local and a remote database. The local database had its own address, not `localhost`, so `auto` did encrypt.

## Test setup

| | |
|---|---|
| CPU | Intel Core i7-7700K, 4 cores / 8 threads, 4.2 GHz base, 4.5 GHz turbo, governor `performance` |
| Host | bare metal, Debian 13, Linux 6.12, default CPU vulnerability mitigations |
| Isolation | Docker 29.10. The server and the local database each pinned to one thread of a different core, `--memory 1g`. Other light services ran on the host, load average below 1 on 8 threads |
| Local database | MariaDB 12.3.4, official image, default settings. TLS 1.3 with the RSA 4096 certificate the server generates |
| Remote database | the same image on a virtual machine, Intel Haswell, limited to one CPU and 1 GB. Reached over its public address, ping 0.37 ms |
| Engine and mods | ReHLDS 3.15.0.896, AMX Mod X 1.10.0.5488, map `de_dust2`, no players. `-pingboost 3 +sys_ticrate 1000`, measured about 940 FPS |
| mysql | `mysql_amxx_i386.so` from AMX Mod X 1.10.0.5488 |
| mariadb-amxx | 0.7.3 from `./build.sh` |

## Results

Time per call from Pawn, median of three runs. Single runs were within 20% of the median with the local database, 21% with the remote one and 75% with the remote one over TLS. "Same" means below 3% locally and below 10% remotely. Natives that create a handle are measured together with `SQL_FreeHandle`.

### Local database

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx | Difference | With TLS |
|---|---:|---:|---:|---:|
| `SQL_ThreadQuery`, 1000 at once, total | 25.4 s | 0.10 s | **262× faster** | 0.14 s |
| `SQL_ThreadQuery`, one after another | 25.5 ms | 1.1 ms | **24× faster** | 1.1 ms |
| `SQL_ThreadQuery`, the call itself | 1.1 µs | 4.1 µs | +3.0 µs | 3.6 µs |
| `SQL_Connect` | 0.21 ms | 0.24 ms | +32 µs | 5.8 ms |
| `SQL_Execute`, `SELECT 1` | 28 µs | 29 µs | same | 42 µs |
| `SQL_Execute`, `REPLACE` | 35 µs | 36 µs | same | 50 µs |
| `SQL_Execute` and reading 100 rows | 0.19 ms | 0.19 ms | same | 0.21 ms |
| `SQL_PrepareQuery` | 0.38 µs | 0.37 µs | same | 0.37 µs |
| `SQL_MakeDbTuple` | 0.47 µs | 0.43 µs | −0.04 µs | 0.43 µs |
| `SQL_ReadResult`, int | 0.14 µs | 0.16 µs | +0.02 µs | 0.16 µs |
| `SQL_ReadResult`, float | 0.29 µs | 0.32 µs | +0.03 µs | 0.32 µs |
| `SQL_ReadResult`, 32 B string | 0.19 µs | 0.20 µs | +0.01 µs | 0.20 µs |
| `SQL_IsNull` | 0.11 µs | 0.12 µs | +0.01 µs | 0.12 µs |
| `SQL_FieldNameToNum` | 0.13 µs | 0.17 µs | +0.04 µs | 0.17 µs |
| `SQL_QuoteString`, 32 B | 0.25 µs | 0.28 µs | +0.03 µs | 0.27 µs |

### Remote database

Natives that do not talk to the database are left out, the results are the same.

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx | Difference | With TLS |
|---|---:|---:|---:|---:|
| `SQL_ThreadQuery`, 1000 at once, total | 26.7 s | 0.75 s | **36× faster** | 0.83 s |
| `SQL_ThreadQuery`, one after another | 26.5 ms | 1.1 ms | **25× faster** | 1.1 ms |
| `SQL_ThreadQuery`, the call itself | 1.2 µs | 4.2 µs | +3.0 µs | 3.7 µs |
| `SQL_Connect` | 0.86 ms | 0.80 ms | same | 10.6 ms |
| `SQL_Execute`, `SELECT 1` | 0.25 ms | 0.25 ms | same | 0.28 ms |
| `SQL_Execute`, `REPLACE` | 0.25 ms | 0.25 ms | same | 0.28 ms |
| `SQL_Execute` and reading 100 rows | 0.60 ms | 0.56 ms | same | 0.64 ms |

### FPS and CPU

Local database. CPU is the time of the whole server process in percent of one thread.

| | mysql, FPS | mariadb-amxx, FPS | mysql, CPU | mariadb-amxx, CPU |
|---|---:|---:|---:|---:|
| Idle | 939 | 939 | 1.3% | 1.4% |
| 20 queries per second | 939 | 938 | 1.5% | 1.5% |
| 1000 queries at once | 939 | 870 | 2.0% for 25.4 s | 52% for 0.10 s |

Notes:

- `mysql` sleeps 25 ms after every threaded query, so a queue of 1000 takes over 25 s whatever the database does.
- mariadb-amxx reuses the connection of the query thread and resets the session after every query. That is why a threaded query costs less than one `SQL_Connect`, also with TLS.
- `SQL_ThreadQuery` itself takes about 3 µs longer than in `mysql`. It runs once per query and the server does not notice it.
- `SQL_Connect` with TLS costs about 5.6 ms more locally. CPU accounting of both containers puts about 70% of it on the database, which signs every handshake with RSA 4096. `openssl speed` on this CPU gives 3.1 ms for one such signature and below 0.03 ms for ECDSA P-256, so a database with an ECDSA certificate connects much faster.

## Repeating it

Build the module and the plugin:

```bash
./build.sh
```

Copy `out/mysql_amxx_i386.so` to `addons/amxmodx/modules/` and `out/mariadb_bench.amxx` to `addons/amxmodx/plugins/`, set the database in `sql.cfg`, add `mariadb_bench.amxx` to `plugins.ini` and start the server. Use an empty database: the plugin drops and creates the tables `bench` and `bench_write`. The plugin blocks the server while it runs, so do not start it with players on. Each result is one line in the console:

```
[bench] SQL_Execute (SELECT 1)|28.85|16384|
```

name, microseconds per call, calls in the timed batch. The last line is `[bench] mariadb_bench done, N failed`. Anything other than `0 failed` means the results are incomplete.
