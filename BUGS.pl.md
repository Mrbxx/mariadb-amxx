<h1 align="center">mariadb-amxx: błędy i różnice względem mysql</h1>

<div align="center">

[English](BUGS.md) | **Polski**

</div>

Błędy oryginalnego modułu `mysql` i to, co w mariadb-amxx działa inaczej. Każdy błąd odtworzyłem na `mysql_amxx_i386.so` z AMXX 1.10.0.5488. Testy są w [`test/harness.cpp`](test/harness.cpp), a każdy build puszcza je na obu modułach.

## Crashe i pamięć

| Sytuacja | mysql | mariadb-amxx |
|---|---|---|
| `SQL_Execute` na zapytaniu z wątku | crash serwera | błąd natywu |
| Wyłączenie serwera po zapytaniu w wątku bez wyników | crash serwera | czyste zamknięcie |
| Ujemny `dataSize` w `SQL_ThreadQuery` | crash serwera | błąd natywu |
| `SQL_Execute` po zwolnieniu bazy | czyta zwolnioną pamięć | błąd zapytania |
| `SQL_NextResultSet`, gdy następny wynik jest pusty | `SQL_MoreResults` wskazuje zwolniony wiersz | brak wierszy |
| Drugie `SQL_FreeHandle` na tym samym uchwycie | może zwolnić uchwyt innego pluginu | błąd natywu |
| Każde `SQL_ThreadQuery` | wyciek forwardu | brak wycieku |
| Nieudane połączenie | wyciek pamięci | brak wycieku |
| Nieudane `dbi_query`, `SQL_SetCharset` na krotce | wyciek pamięci | brak wycieku |
| Duży wynik zapytania w wątku | pamięć zajęta do wyłączenia serwera | zwolniona po callbacku |

## Zapytania i wyniki

| Sytuacja | mysql | mariadb-amxx |
|---|---|---|
| Zapytanie dłuższe niż 4095 znaków, w wątku 16383 | ucięte i wykonane, nawet bez `WHERE` | wykonane w całości albo błąd natywu |
| Kilka callbacków w jednej klatce | odwrotna kolejność | kolejność wysłania |
| `SQL_ThreadQuery` bez danych | callback dostaje dane poprzedniego zapytania | puste dane |
| Nowy uchwyt utworzony w callbacku po zwolnieniu zapytania | znika po callbacku | zostaje |
| Kilka poleceń bez wyników w jednym zapytaniu | `Commands out of sync` | działa |
| `SELECT; SET; SELECT` w jednym zapytaniu | `Commands out of sync` przy następnym | działa |
| Drugie `SQL_Execute` zapytania z kilkoma wynikami | gubi dalsze wyniki | komplet wyników |
| Błąd w drugim poleceniu zapytania | zgłasza sukces | zgłasza błąd |
| Błąd bazy w trakcie czytania wierszy | pusty tekst błędu | pełny tekst błędu |

## Teksty i liczby

| Sytuacja | mysql | mariadb-amxx |
|---|---|---|
| `SQL_QuoteString` do za małego bufora | `\'` ucięte do samego `\` | ucięte przed `\'` |
| Długość zwracana przez `SQL_QuoteString` po ucięciu | sprzed ucięcia, więc doklejanie pisze poza tablicę | długość tekstu w buforze |
| Tekst UTF-8 dłuższy niż bufor | ucięty w połowie znaku, baza odrzuca zapis | ucięty na granicy znaku |
| Liczba od 2147483648 do 4294967295 | zawsze 2147483647 | ujemna, z tymi samymi bitami co w `SQL_GetInsertId` |

## Zmiana mapy

| Sytuacja | mysql | mariadb-amxx |
|---|---|---|
| Uchwyty i połączenia niezwolnione przez pluginy | zostają otwarte | zwolnione |
| Baza nie odpowiada | timeout na każde zapytanie w kolejce | jeden timeout na całą kolejkę |
| `SQL_ThreadQuery` z callbacku | odrzucone | wykonane |

## Co działa inaczej

- `SQL_PrepareQuery` z tekstem, który po sformatowaniu ma 4092 znaki lub więcej, zgłasza błąd natywu. AMXX ucina sformatowany tekst na 4095 znakach i moduł nie może odzyskać reszty. Gotowe zapytanie przekaż jako `"%s"`, wtedy limitu nie ma.
- Przy zmianie mapy serwer czeka na kolejkę nie dłużej niż `mysql_timeout`, plus na zapytanie, które już trwa. Pozostałe dostają w callbacku błąd `2013`.
- Nieużywane połączenie wątku zamyka się po 5 s, przy zmianie mapy i wtedy, gdy baza odrzuci nowe połączenie z powodu limitu.
- MySQL starszy niż 5.7, MariaDB starsza niż 10.2 i serwery z `init_connect` dostają nowe połączenie na każde zapytanie w wątku.
- Gdy baza odrzuci połączenie, kod błędu to `2002`. Moduł `mysql` zwracał `2003`.
- `LOAD DATA LOCAL INFILE` nie działa. W `mysql` było włączone, więc baza mogła zażądać dowolnego pliku, który serwer gry może odczytać, na przykład `sql.cfg` z hasłem. Dane z pliku wczytuj zwykłymi `INSERT`.
- Użytkownik bazy z hasłem w formacie sprzed MySQL 4.1 nie zaloguje się.
- Gdy jedno zapytanie ma kilka `SELECT` po średniku, odczytaj wszystkie wyniki przez `SQL_NextResultSet`, zanim puścisz następne na tym samym połączeniu. Inaczej dalsze wyniki przepadają. Zwykłego `SELECT` to nie dotyczy.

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

  Gdyby `INSERT` poszedł przed `SQL_NextResultSet`, liczba banów by przepadła, a `bans` zostałoby równe 0. Callback `SQL_ThreadQuery` dostaje tylko pierwszy wynik, tak samo jak w `mysql`, więc tam każdy `SELECT` wysyłaj osobno.

Jedna rzecz jest taka sama w obu modułach, a łatwo się na niej potknąć. Po zerwaniu połączenia `SQL_Execute` łączy się ponownie, ale zmienne sesji, tabele tymczasowe i otwarta transakcja przepadają. Kodowanie ustawiaj przez `SQL_SetCharset`, bo `SET NAMES` też przepada.

## Poprawki w MariaDB Connector/C

[`module.Dockerfile`](module.Dockerfile) zmienia dwie linie w Connector/C 3.4.12:

- `mariadb_reconnect` używał tekstu błędu z serwera jako formatu `printf`, więc złośliwa baza mogła wywrócić serwer. MariaDB naprawiła to w [CONC-882](https://github.com/mariadb-corporation/mariadb-connector-c/commit/711fa833eaccc154a62bc532f9e10376d0912844), ale nie wydała jeszcze wersji z tą poprawką.
- Przy chwilowej awarii DNS klient ponawiał pytanie o adres, aż minął `mysql_timeout`, a `SQL_Connect` blokował w tym czasie serwer. Teraz od razu zwraca błąd.
