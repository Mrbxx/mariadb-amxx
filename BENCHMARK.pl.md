<h1 align="center">mariadb-amxx: pomiar wydajności</h1>

<div align="center">

[English](BENCHMARK.md) | **Polski**

</div>

Jak zmierzono liczby z README, na czym i jak to powtórzyć.

## Metoda

Pomiar robi plugin [`test/mariadb_bench.sma`](test/mariadb_bench.sma), więc mierzy moduł tak, jak używają go pluginy: Pawn wywołuje natyw przez AMXX na działającym HLDS. Ten sam `.amxx` działał na oryginalnym `mysql_amxx_i386.so` i na mariadb-amxx.

**Zegar.** `engfunc(EngFunc_Time)`. W ReHLDS zwraca `Sys_FloatTime()`, które przy każdym wywołaniu czyta `clock_gettime(CLOCK_MONOTONIC)`. To czas rzeczywisty, więc obejmuje też czekanie na bazę.

**Sprawdzenie wyników.** Przed pomiarem każdy natyw jest wywoływany raz i jego wynik jest sprawdzany, na przykład wartość odczytana z kolumny albo liczba wierszy. Natyw, który zawiedzie, wypisuje `FAILED` i nie jest mierzony. Zapytania z wątku są sprawdzane w callbacku, każde z osobna.

**Pomiar.** Dla każdego natywu plugin puszcza partię 1 wywołania, potem 2, 4, 8 i tak dalej, aż jedna partia potrwa co najmniej 0,25 s. Liczy się tylko ta ostatnia. Ta sama pętla z pustym przypadkiem jest wypisywana jako `loop overhead`. Trwa 0,04 µs i nie jest odejmowana.

**Zapytania w wątku.** Trzy liczby, wszystkie dla `SELECT 1`:

- *jedno po drugim*: 200 zapytań, każde wysłane z callbacka poprzedniego. Moduł wywołuje callbacki raz na klatkę serwera, więc wynik nie zejdzie poniżej jednej klatki, czyli ok. 1,1 ms w tym teście.
- *samo wywołanie*: na jak długo `SQL_ThreadQuery` zatrzymuje serwer, zmierzone na 1000 wywołań.
- *1000 naraz*: czas od pierwszego wywołania do ostatniego callbacka.

**FPS i procesor.** Plugin liczy klatki w `FM_StartFrame` i czyta czas procesora z `/proc/self/stat`: przez 10 s w spoczynku, przez 10 s przy zapytaniu co 50 ms i w czasie kolejki 1000 zapytań. Czas procesora ma dokładność 10 ms, więc przy krótkiej kolejce wynik w procentach jest przybliżony.

**Tabele.** Typu `MEMORY`, żeby dysk bazy nie wpływał na wynik.

**Przebiegi.** Trzy starty serwera dla każdego z sześciu wariantów, na zmianę: `mysql` z AMXX, mariadb-amxx i mariadb-amxx z `mysql_tls auto`, każdy z bazą lokalną i zdalną. Lokalna baza miała własny adres, inny niż `localhost`, więc `auto` szyfrowało połączenie.

## Konfiguracja testu

| | |
|---|---|
| Procesor | Intel Core i7-7700K, 4 rdzenie / 8 wątków, 4,2 GHz bazowo, 4,5 GHz turbo, governor `performance` |
| Maszyna | fizyczna, Debian 13, Linux 6.12, domyślne zabezpieczenia przed lukami procesora |
| Izolacja | Docker 29.10. Serwer i lokalna baza przypięte do jednego wątku na dwóch różnych rdzeniach, `--memory 1g`. Na maszynie działały inne lekkie usługi, obciążenie poniżej 1 na 8 wątków |
| Baza lokalna | MariaDB 12.3.4, oficjalny obraz, domyślne ustawienia. TLS 1.3 z certyfikatem RSA 4096, który serwer generuje sam |
| Baza zdalna | ten sam obraz na maszynie wirtualnej, Intel Haswell, limit jednego procesora i 1 GB. Połączenie po publicznym adresie, ping 0,37 ms |
| Silnik i mody | ReHLDS 3.15.0.896, AMX Mod X 1.10.0.5488, mapa `de_dust2`, bez graczy. `-pingboost 3 +sys_ticrate 1000`, zmierzone ok. 940 FPS |
| mysql | `mysql_amxx_i386.so` z AMX Mod X 1.10.0.5488 |
| mariadb-amxx | 0.7.3 z `./build.sh` |

## Wyniki

Czas jednego wywołania z Pawn, mediana z trzech przebiegów. Przy lokalnej bazie pojedyncze przebiegi różniły się od mediany najwyżej o 20%, przy zdalnej o 21%, a przy zdalnej z TLS o 75%. „Bez różnicy” znaczy mniej niż 3% lokalnie i mniej niż 10% zdalnie. Natywy, które tworzą uchwyt, są mierzone razem z `SQL_FreeHandle`.

### Baza lokalna

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx | Różnica | Z TLS |
|---|---:|---:|---:|---:|
| `SQL_ThreadQuery`, 1000 naraz, łącznie | 25,4 s | 0,10 s | **262× szybciej** | 0,14 s |
| `SQL_ThreadQuery`, jedno po drugim | 25,5 ms | 1,1 ms | **24× szybciej** | 1,1 ms |
| `SQL_ThreadQuery`, samo wywołanie | 1,1 µs | 4,1 µs | +3,0 µs | 3,6 µs |
| `SQL_Connect` | 0,21 ms | 0,24 ms | +32 µs | 5,8 ms |
| `SQL_Execute`, `SELECT 1` | 28 µs | 29 µs | bez różnicy | 42 µs |
| `SQL_Execute`, `REPLACE` | 35 µs | 36 µs | bez różnicy | 50 µs |
| `SQL_Execute` i odczyt 100 wierszy | 0,19 ms | 0,19 ms | bez różnicy | 0,21 ms |
| `SQL_PrepareQuery` | 0,38 µs | 0,37 µs | bez różnicy | 0,37 µs |
| `SQL_MakeDbTuple` | 0,47 µs | 0,43 µs | −0,04 µs | 0,43 µs |
| `SQL_ReadResult`, int | 0,14 µs | 0,16 µs | +0,02 µs | 0,16 µs |
| `SQL_ReadResult`, float | 0,29 µs | 0,32 µs | +0,03 µs | 0,32 µs |
| `SQL_ReadResult`, tekst 32 B | 0,19 µs | 0,20 µs | +0,01 µs | 0,20 µs |
| `SQL_IsNull` | 0,11 µs | 0,12 µs | +0,01 µs | 0,12 µs |
| `SQL_FieldNameToNum` | 0,13 µs | 0,17 µs | +0,04 µs | 0,17 µs |
| `SQL_QuoteString`, 32 B | 0,25 µs | 0,28 µs | +0,03 µs | 0,27 µs |

### Baza zdalna

Bez natywów, które nie łączą się z bazą, bo ich wyniki są takie same.

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx | Różnica | Z TLS |
|---|---:|---:|---:|---:|
| `SQL_ThreadQuery`, 1000 naraz, łącznie | 26,7 s | 0,75 s | **36× szybciej** | 0,83 s |
| `SQL_ThreadQuery`, jedno po drugim | 26,5 ms | 1,1 ms | **25× szybciej** | 1,1 ms |
| `SQL_ThreadQuery`, samo wywołanie | 1,2 µs | 4,2 µs | +3,0 µs | 3,7 µs |
| `SQL_Connect` | 0,86 ms | 0,80 ms | bez różnicy | 10,6 ms |
| `SQL_Execute`, `SELECT 1` | 0,25 ms | 0,25 ms | bez różnicy | 0,28 ms |
| `SQL_Execute`, `REPLACE` | 0,25 ms | 0,25 ms | bez różnicy | 0,28 ms |
| `SQL_Execute` i odczyt 100 wierszy | 0,60 ms | 0,56 ms | bez różnicy | 0,64 ms |

### FPS i procesor

Baza lokalna. Procesor to czas całego procesu serwera w procentach jednego wątku.

| | mysql, FPS | mariadb-amxx, FPS | mysql, procesor | mariadb-amxx, procesor |
|---|---:|---:|---:|---:|
| W spoczynku | 939 | 939 | 1,3% | 1,4% |
| 20 zapytań na sekundę | 939 | 938 | 1,5% | 1,5% |
| 1000 zapytań naraz | 939 | 870 | 2,0% przez 25,4 s | 52% przez 0,10 s |

Uwagi do wyników:

- `mysql` po każdym zapytaniu w wątku czeka 25 ms, więc kolejka 1000 zapytań trwa ponad 25 s niezależnie od bazy.
- mariadb-amxx używa w wątku tego samego połączenia i po każdym zapytaniu czyści sesję. Dlatego zapytanie w wątku kosztuje mniej niż jedno `SQL_Connect`, także z TLS.
- Samo wywołanie `SQL_ThreadQuery` trwa o ok. 3 µs dłużej niż w `mysql`. Zdarza się raz na zapytanie i serwer tego nie odczuje.
- `SQL_Connect` z TLS trwa lokalnie o ok. 5,6 ms dłużej. Z pomiaru czasu procesora obu kontenerów wynika, że ok. 70% zużywa baza, bo przy każdym połączeniu podpisuje kluczem RSA 4096. `openssl speed` na tym procesorze pokazuje 3,1 ms na jeden taki podpis i poniżej 0,03 ms dla ECDSA P-256, więc z certyfikatem ECDSA baza łączy się dużo szybciej.

## Powtórzenie pomiaru

Zbuduj moduł i plugin:

```bash
./build.sh
```

Skopiuj `out/mysql_amxx_i386.so` do `addons/amxmodx/modules/`, a `out/mariadb_bench.amxx` do `addons/amxmodx/plugins/`, ustaw bazę w `sql.cfg`, dopisz `mariadb_bench.amxx` do `plugins.ini` i uruchom serwer. Użyj pustej bazy: plugin kasuje i tworzy tabele `bench` i `bench_write`. Na czas pomiaru plugin blokuje serwer, więc nie uruchamiaj go przy graczach. Każdy wynik to jedna linia w konsoli:

```
[bench] SQL_Execute (SELECT 1)|28.85|16384|
```

nazwa, mikrosekundy na wywołanie, liczba wywołań w zmierzonej partii. Ostatnia linia to `[bench] mariadb_bench done, N failed`. Cokolwiek innego niż `0 failed` znaczy, że wyniki są niepełne.
