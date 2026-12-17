<p align="center">
  <img src="https://banly.eu/banly-18.png" alt="Banly" width="148">
</p>

<h1 align="center">mariadb-amxx</h1>

<p align="center">
  Natywy MySQL dla AMX Mod X oparte na MariaDB Connector/C.
</p>

<div align="center">

[English](README.md) | **Polski**

</div>

## Dlaczego powstał ten moduł?

Pluginy AMXX łączą się z bazą przez klienta MySQL 5.5, który od 2018 roku nie dostał żadnej poprawki. Nie zaloguje się na domyślne konto MySQL 8, nie umie szyfrować połączenia, po każdym zapytaniu w wątku śpi 25 ms, a źle użyty natyw potrafi wywrócić cały serwer. Ten moduł daje pluginom zamiast tego aktualnego klienta MariaDB i wątek zapytań napisany od nowa.

Podmieniasz jeden plik, a pluginy działają dalej bez kompilowania od nowa. Każdy build puszcza te same testy na tym module i na oryginalnym `mysql_amxx_i386.so`. Oryginał oblewa ponad co piąty.

## Natywy

| Obszar | Natywy |
|---|---|
| Połączenie | `SQL_MakeDbTuple`, `SQL_Connect`, `SQL_SetCharset`, `SQL_FreeHandle` |
| Zapytania | `SQL_PrepareQuery`, `SQL_Execute`, `SQL_ThreadQuery`, `SQL_QueryError`, `SQL_GetQueryString` |
| Wyniki | `SQL_NumResults`, `SQL_MoreResults`, `SQL_NextRow`, `SQL_Rewind`, `SQL_NextResultSet`, `SQL_ReadResult`, `SQL_IsNull` |
| Kolumny | `SQL_NumColumns`, `SQL_FieldNumToName`, `SQL_FieldNameToNum` |
| Zapis | `SQL_AffectedRows`, `SQL_GetInsertId` |
| Escapowanie | `SQL_QuoteString`, `SQL_QuoteStringFmt` |
| Sterownik | `SQL_GetAffinity`, `SQL_SetAffinity` |
| Stare DBI | `dbi_*` |

Sygnatury i opisy: `sqlx.inc` i `dbi.inc` z AMXX.

- `SQL_ThreadQuery` używa jednego połączenia do wielu zapytań i po każdym czyści sesję. Transakcje, blokady, zmienne i tabele tymczasowe nie przechodzą na następne zapytanie.
- Zapytanie z wątku nigdy nie jest wysyłane dwa razy, także po zerwaniu połączenia.
- Długie zapytania przekazuj do `SQL_PrepareQuery` jako `"%s"`. Tekst, który po sformatowaniu ma 4092 znaki lub więcej, zgłasza błąd natywu.
- Archaiczne `dbi.inc` też działa, zachowane dla potomnych. Jeśli twój plugin nadal go używa, to pewnie jest starszy niż część graczy na serwerze.

## Co poprawia względem mysql?

| | mysql (AMXX 1.10.0.5488) | mariadb-amxx |
|---|---|---|
| Logowanie | `mysql_native_password` | też `caching_sha2_password`, `ed25519` |
| Szyfrowanie | brak | TLS 1.2, TLS 1.3 |
| Połączenia w wątku | nowe na każde zapytanie | jedno na wiele zapytań |
| Za długie zapytanie | ucięte i wykonane, nawet bez `WHERE` | wykonane w całości albo błąd natywu |
| `LOAD DATA LOCAL INFILE` | wysyła pliki serwera do bazy | zablokowane |
| `SQL_Execute` na zapytaniu z wątku | crash serwera | błąd natywu |
| Wyłączenie serwera po zapytaniu w wątku bez wyników | crash serwera | czyste zamknięcie |
| Doklejanie po uciętym `SQL_QuoteString` | zapis poza tablicę pluginu | poprawna długość |
| Drugie `SQL_FreeHandle` na tym samym uchwycie | może zwolnić uchwyt innego pluginu | błąd natywu |
| Kilka callbacków w jednej klatce | odwrotna kolejność | kolejność wysłania |
| Pamięć | wyciek przy każdym `SQL_ThreadQuery` | brak wycieku |

Pełna lista błędów i wszystko, co działa inaczej: [BUGS.pl.md](BUGS.pl.md).

## Ustawienia

Opcjonalne, w `addons/amxmodx/configs/core.ini`.

| Klucz | Wartości | Domyślnie |
|---|---|---|
| `mysql_timeout` | sekundy | `60` |
| `mysql_tls` | `off`, `auto`, `verify` | `off` |
| `mysql_tls_ca` | ścieżka bezwzględna do pliku CA dla `verify` | CA systemu |
| `mysql_charset` | kodowanie połączenia | `latin1` |

- Do bazy przez internet używaj tylko `verify`. `auto` szyfruje, ale nie sprawdza certyfikatu, i pomija localhost.
- `latin1` zostaje domyślne, bo tak zapisywał moduł `mysql`. Inne kodowanie popsuje polskie znaki w istniejącej bazie, w nowej ustaw `utf8mb4`.

## Instalacja

Rozpakuj paczkę z wydania do `cstrike/`. Nadpisze `mysql_amxx_i386.so`, więc zachowaj kopię. Wymaga AMXX 1.10 na Linuksie z glibc 2.28 lub nowszym. `mariadb_test.amxx` sprawdza moduł na działającym serwerze, `mariadb_bench.amxx` go mierzy.

Sprawdzony na MySQL 5.6, 5.7, 8.4, 9 i MariaDB 10.2, 10.5, 12.3.

## Wydajność

`mariadb_bench` na ReHLDS 3.15 / AMXX 1.10.0.5488 przy 1000 FPS, MariaDB 12.3, Docker przypięty do jednego wątku i7-7700K, mediana z trzech przebiegów. Czas z Pawn.

| Natyw | mysql (AMXX 1.10.0.5488) | mariadb-amxx |
|---|---|---|
| `SQL_ThreadQuery`, 1000 naraz | 25,4 s | 0,10 s |
| `SQL_ThreadQuery`, 1000 naraz, zdalna baza | 26,7 s | 0,75 s |
| `SQL_ThreadQuery`, jedno po drugim | 25,5 ms | 1,1 ms |
| `SQL_Connect` | 0,21 ms | 0,24 ms |
| `SQL_Connect` z TLS | brak | 5,8 ms |
| `SQL_Execute` i odczyt 100 wierszy | 0,19 ms | 0,19 ms |
| `SQL_Execute` (`SELECT 1`) | 28 µs | 29 µs |
| `SQL_ReadResult`, `SQL_IsNull`, `SQL_FieldNameToNum` | 0,11–0,29 µs | 0,12–0,32 µs |

Callbacki wywoływane są raz na klatkę, więc 1,1 ms to jedna klatka serwera. Przy 20 zapytaniach na sekundę moduł nie rusza FPS. Metoda, konfiguracja i pełne wyniki: [BENCHMARK.pl.md](BENCHMARK.pl.md).

## Budowanie

```bash
./build.sh
```

Docker buildx, build powtarzalny. Uruchamia testy na prawdziwej MariaDB, fuzzer i sprawdzenie gotowego `.so`.

## Licencja

[GPL-3.0-or-later](LICENSE). Kod oparty na module `mysql` z [AMXX](https://github.com/alliedmodders/amxmodx). Moduł zawiera statycznie wkompilowane [MariaDB Connector/C](https://github.com/mariadb-corporation/mariadb-connector-c) na licencji [LGPL-2.1](https://github.com/mariadb-corporation/mariadb-connector-c/blob/3.4/COPYING.LIB), zmienione w [module.Dockerfile](module.Dockerfile), i [OpenSSL](https://github.com/openssl/openssl) na licencji [Apache-2.0](https://github.com/openssl/openssl/blob/master/LICENSE.txt).
