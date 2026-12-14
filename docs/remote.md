# Zdalne i lokalne sterowanie usługą Niuchacz

## Cel dokumentu

Ten dokument opisuje proponowaną rozbudowę usługi Niuchacz o możliwość wysyłania poleceń z wiersza poleceń, w tym przez SSH.

Interfejs użytkownika ma być dostarczony jako prosty skrypt Bash:

```text
/usr/bin/niuchaczctl
```

Obsługa SSH jest warstwą dostępu. Sama aplikacja nie musi udostępniać osobnego portu sieciowego ani implementować SSH. Jeśli host jest dostępny przez SSH, administrator może uruchamiać:

```bash
ssh host niuchaczctl status
```

Cykl życia usługi — uruchamianie, zatrzymanie i restart — powinien być nadal zarządzany przez systemd.

## Założenia projektowe

### Pożądane

- prosty program do ręcznych poleceń i automatyzacji,
- użycie skryptu Bash zamiast osobnego kompilowanego klienta C,
- Unix socket jako lokalny transport wewnątrz hosta,
- SSH jako transport zdalny,
- telemetria w osobnym, dostępnym tylko do odczytu gnieździe,
- możliwość rozszerzania poleceń bez przebudowywania aplikacji kontrolnej,
- czytelne odpowiedzi tekstowe i opcjonalne JSON,
- bez wykonywania tekstu poleceń jako kodu powłoki po stronie daemon-a.

### Niezalecane

- dodawanie otwartego portu TCP do samego procesu Niuchacz,
- używanie `/tmp` do trwałych socketów administracyjnych,
- implementowanie pełnego serwera SSH wewnątrz aplikacji,
- przekazywanie dowolnych komend powłoki przez control socket,
- wykonywanie `shutdown`, `restart` lub `reload` bezpośrednio z kontrolnego socketu,
- używanie procesu głównego jako serwera autoryzacji użytkowników.

## Architektura docelowa

```text
┌──────────────────────────────────────┐
│ Administrator / skrypt automatyczny │
└──────────────────┬───────────────────┘
                   │ lokalnie lub przez SSH
                   ▼
┌──────────────────────────────────────┐
│ /usr/bin/niuchaczctl                 │
│ skrypt Bash                          │
│                                      │
│ - parser polecenia                   │
│ - połączenie z socketem              │
│ - formatowanie wyniku                │
│ - wywołanie systemctl               │
│ - obsługa kodów wyjścia             │
└──────────────┬───────────┬───────────┘
               │           │
               ▼           ▼
      control socket   systemctl
  /run/niuchacz/control.sock
               │
               ▼
┌──────────────────────────────────────┐
│ niuchacz.out                         │
│                                      │
│ main.c                               │
│ ├─ control socket listener           │
│ ├─ Work Manager                      │
│ ├─ Process Manager                   │
│ └─ dane telemetrii                   │
└──────────────────────────────────────┘
```

## Docelowy zakres poleceń

### Polecenia odczytowe

```bash
niuchaczctl ping
niuchaczctl status
niuchaczctl workers
niuchaczctl workers list
niuchaczctl workmgr
niuchaczctl telemetry
niuchaczctl telemetry list
niuchaczctl telemetry get psmgr.status
niuchaczctl telemetry get workmgr.status
niuchaczctl telemetry get psmgr.active_count
```

Opcjonalnie:

```bash
niuchaczctl status --json
niuchaczctl telemetry --json
niuchaczctl telemetry watch psmgr.status
```

### Polecenia systemd

```bash
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
```

Te polecenia powinny być delegowane do systemctl, a nie wysyłane jako polecenia kontrolne do daemon-a.

```text
niuchaczctl stop     -> systemctl stop niuchacz
niuchaczctl restart  -> systemctl restart niuchacz
niuchaczctl reload   -> systemctl reload niuchacz
```

Do poleceń restartowych można użyć `sudo` albo polkit. Nie należy jednak przyznawać `niuchaczctl` pełnego prawa administratora.

# Etapy implementacji

Każdy etap można wdrożyć niezależnie. Dalsze etapy mogą korzystać z wyników etapu wcześniejszego, ale nie wymagają implementacji wszystkich pozostałych funkcji naraz.

---

## Etap 1 — Minimalny control socket i polecenie `ping`

### Cel

Zbudować najprostszą zamkniętą ścieżkę komunikacji:

```text
niuchaczctl ping
  -> Unix socket
  -> proces Niuchacz
  -> odpowiedź PONG
```

Jest to podstawowy test, czy daemon żyje i czy odpowiednio działa obsługa socketu.

### Modyfikacje w aplikacji

Dodać do `main.c` start modułu control socket albo osobny moduł:

```text
src/control/control.h
src/control/control.c
```

Pierwsza wersja może zawierać tylko:

- `socket(AF_UNIX, SOCK_STREAM, 0)`,
- `bind()`,
- `listen()`,
- `accept()`,
- `read()` jednej linii,
- zwrócenie `PONG` dla `ping`,
- zamknięcie połączenia.

Domyślna ścieżka socketu:

```text
/run/niuchacz/control.sock
```

Nie należy na tym etapie korzystać z `/tmp/niuchacz*`.

Socket należy utworzyć po inicjalizacji podstawowych komponentów i zamknąć podczas shutdownu aplikacji.

### Integracja z główną pętlą

Najprostsza implementacja może okresowo wywoływać:

```c
control_periodic_check();
```

w istniejącym loopie `main.c` co około 250 ms.

Lepsza implementacja długoterminowa wykorzysta deskryptor control socketu razem z `poll()`. Pozwala to natychmiastowo obsłużyć połączenia bez czekania na sleep w głównej pętli.

### Skrypt `niuchaczctl`

Proponowana minimalna struktura:

```bash
#!/usr/bin/env bash

set -u

CONTROL_SOCKET="/run/niuchacz/control.sock"

if [[ $# -ne 1 || $1 != "ping" ]]; then
    echo "Usage: niuchaczctl ping" >&2
    exit 2
fi

if [[ ! -S "$CONTROL_SOCKET" ]]; then
    echo "niuchacz control socket unavailable" >&2
    exit 3
fi

printf 'ping\n' | socat - UNIX-CONNECT:"$CONTROL_SOCKET"
```

Preferowane jest użycie narzędzia `nc -U`, `socat` lub implementacji połączenia w Bash przez `/dev/tcp`? `/dev/tcp` obsługuje TCP, a nie Unix socket, dlatego nie jest odpowiednie.

Wymagania skryptu:

- nie należy łączyć go z `telnet`,
- potrzebna musi być dobrze określona metoda `nc -U` albo `socat`,
- skrypt powinien sprawdzać dostępność narzędzia i socketu,
- powinien zwracać kod wyjścia inny niż zero, jeśli daemon nie odpowiada,
- powinien obsługiwać końce linii i timeout.

Przykładowa obsługa zależności:

```bash
if command -v socat >/dev/null 2>&1; then
    CLIENT=socat
elif command -v nc >/dev/null 2>&1; then
    CLIENT=nc
else
    echo "required: socat or nc" >&2
    exit 1
fi
```

Przykładowa użyteczna konfiguracja systemd:

```ini
RuntimeDirectory=niuchacz
RuntimeDirectoryMode=0750
```

### Protokół początkowy

```text
Client: ping
Server: PONG
```

Proponowany format bardziej rozbudowany:

```text
OK
PONG
```

W późniejszych etapach pierwsza linia może być kodem statusu, a pozostałe polami odpowiedzi:

```text
OK
key=value
```

### Testy etapu 1

- daemon uruchamia socket,
- `niuchaczctl ping` zwraca `PONG`,
- bez działającego daemon-a skrypt zwraca sensowny komunikat,
- połączenia po rozłączeniu nie pozostawiają już używanych deskryptorów,
- kolejne 100 połączeń działa bez wycieków,
- socket jest usuwany podczas shutdownu,
- po ponownym starcie stare sockety nie blokują uruchomienia,
- nieznane polecenie jest odrzucane,
- zbyt długie polecenie jest odrzucane,
- brak uprawnień do socketu daje czytelny błąd.

### Rezultat etapu 1

Po tym etapie działa:

```bash
niuchaczctl ping
```

oraz podstawowa, lokalna komunikacja procesu zarządcza z procesem daemon-a.

---

## Etap 2 — Polecenia statusu i informacji o workerach

### Cel

Udostępnić podstawowy stan aplikacji:

```bash
niuchaczctl status
niuchaczctl workers
niuchaczctl workers list
niuchaczctl workmgr
```

### Dane do udostępnienia

#### Work Manager

Obecny interfejs zawiera:

- wielkość ring buffera,
- minimum i maksimum workerów,
- liczbę aktywnych workerów,
- liczbę zarejestrowanych typów operacji,
- kolejkowanie operacji przez `workmgr_enqueue_work()`.

Proponowane snapshoty:

```c
typedef struct {
    size_t ring_buffer_bytes;
    int min_consumers;
    int max_consumers;
    int active_consumers;
    size_t registered_work_count;
} WorkManagerSnapshot_t;

int workmgr_snapshot(WorkManagerSnapshot_t *snapshot);
```

#### Process Manager

Obecna tablica PSMGR zawiera:

- PID,
- nazwę procesu,
- flagę aktywności.

Proponowana struktura odpowiedzi:

```c
typedef struct {
    pid_t pid;
    char name[64];
    bool is_active;
} ProcessSnapshot_t;

typedef struct {
    ProcessSnapshot_t *items;
    size_t item_count;
    size_t capacity;
} ProcessManagerSnapshot_t;

int psmgr_snapshot(ProcessManagerSnapshot_t *snapshot);
void psmgr_snapshot_free(ProcessManagerSnapshot_t *snapshot);
```

### Ważne ograniczenie fork()

Workerzy są uruchamiani przez `fork()`. Przypomnienie:

- `g_process_table` ma dane w procesie głównym,
- każdy worker dostaje kopię pamięci po `fork()`,
- zmiana tablicy w workerze nie zmienia jej w procesie głównym.

Informacje o PID-ach, stanach i nazwach workerów powinny być pobierane wyłącznie przez główny proces PSMGR.

### Synchronizacja

Odczyt stanu nie może bezpośrednio czytać z wielu wątków bez kontroli stanu. Należy użyć jednego z:

- mutexa,
- read/write lock,
- odczytu przez główną pętlę,
- atomowych wartości dla prostych liczników.

Nie trzeba natychmiast usuwać istniejących telemetry entries. Nowa kontrolna warstwa może korzystać z nich po dodaniu mechanizmu snapshotowego.

### Przykładowe polecenie `status`

```text
$ niuchaczctl status
```

Proponowany wynik:

```text
daemon.state=running
daemon.pid=1234
workers.active=2
workers.minimum=2
workers.maximum=4
work_types.registered=1
ring_buffer.bytes=536870912
telemetry.available=yes
```

### Przykładowe polecenie `workers`

```text
$ niuchaczctl workers
```

Proponowany wynik:

```text
PID      NAME             STATE
12812    QUEUE_CONSUMER   ACTIVE
12813    QUEUE_CONSUMER   ACTIVE

active=2
maximum_slots=32
```

### Przykładowe polecenie `workmgr`

```text
$ niuchaczctl workmgr
```

Proponowany wynik:

```text
ring_buffer.bytes=536870912
workers.minimum=2
workers.maximum=4
workers.active=2
registered_work_types=1
```

### JSON

Do automatyzacji można później zwracać:

```json
{
  "status": "ok",
  "daemon": {
    "state": "running",
    "pid": 1234
  },
  "workers": {
    "active": 2,
    "minimum": 2,
    "maximum": 4
  },
  "ring_buffer_bytes": 536870912
}
```

JSON powinien być generowany przez control layer lub przez skrypt `niuchaczctl` na podstawie odpowiedzi tekstowej. Preferowane jest implementowanie spójnego JSON po stronie daemon-a, jeśli odpowiedź będzie wykorzystywana przez niezależne narzędzia.

### Polecenia w skrypcie

Skrypt może na tym etapie rozpoznawać:

```bash
case "${1:-}" in
    ping)     ... ;;
    status)   ... ;;
    workers)  ... ;;
    workmgr)  ... ;;
    help)     ... ;;
    *)        usage >&2; exit 2 ;;
esac
```

Nie powinien wykonywać dowolnego fragmentu argumentów jako polecenia powłoki.

### Testy etapu 2

- aktywni i nieaktywni workerzy są pokazani poprawnie,
- kończący się worker zostaje aktualnie usunięty z snapshotu,
- po restart/czyszczeniu PSMGR wynik ma się zerować,
- liczba workerów nie przekracza maksymalnego limitu,
- dynamiczne rozszerzenie slotów PSMGR nie psuje listy,
- równoległy odczyt `status` i `waitpid()` nie powoduje wyścigów,
- telemetria i snapshot nie są rozjazdowane,
- nieznany typ workerów jest poprawnie odrzucany w protokole.

### Rezultat etapu 2

Po tym etapie działają polecenia:

```bash
niuchaczctl status
niuchaczctl workers
niuchaczctl workmgr
```

oraz admin może zobaczyć wszystkie istotne dane o procesach bez bezpośredniego zabijania lub restartowania usługi.

---

## Etap 3 — Pełna telemetria i uproszczony endpoint read-only

### Stan obecny

Moduł telemetrii już zawiera:

- listy telemetrii,
- wartości typu counter i gauge,
- drzewo artyklowe,
- socket Unix,
- generowanie JSON snapshotu.

Obecna ścieżka:

```text
/tmp/niuchacz-monitor.sock
```

Powinna zostać zastąpiona przez zarządzaną przez systemd lokalizację:

```text
/run/niuchacz/telemetry.sock
```

### Dlaczego osobny endpoint telemetrii

Control socket powinien być przeznaczony dla wszystkich kontroli i odczytów administracyjnych. Telemetry socket może mieć osobne uprawnienia i osobne ograniczenia mniejszego zakresu.

Przykład:

```text
control.sock  -> autoryzowane polecenia administracyjne
telemetry.sock -> tylko odczyt metryk
```

### Polecenia CLI

```bash
niuchaczctl telemetry
niuchaczctl telemetry list
niuchaczctl telemetry get psmgr.status
niuchaczctl telemetry get workmgr.status
niuchaczctl telemetry get psmgr.active_count
niuchaczctl telemetry --json
```

### Pełny snapshot

Powinien mieć strukturę zgodną z istniejącym JSON:

```json
{
  "metrics": [
    {
      "list": "psmgr.status",
      "entries": [
        {"key": "psmgr.active_count", "value": 2},
        {"key": "psmgr.total_spawned", "value": 2},
        {"key": "psmgr.workers_count", "value": 2}
      ]
    },
    {
      "list": "workmgr.status",
      "entries": [
        {"key": "workmgr.total_work_types", "value": 1},
        {"key": "workmgr.active_workers", "value": 2},
        {"key": "workmgr.total_spawned", "value": 2}
      ]
    }
  ]
}
```

Istniejący generator JSON w `telemetry.c` powinien zostać:

- sprawdzony pod kątem niepełnych odpowiedzi,
- zabezpieczony przed przepełnieniem bufora,
- sprawdzony pod kątem końca ciągu,
- poprawiony pod kątem poprawnego escaping JSON dla nazw,
- przeniesiony na definicję ścieżki z systemd lub konfiguracji.

### Lista metryk

Polecenie:

```bash
niuchaczctl telemetry list
```

powinno pokazać nazwy list i liczby wpisów:

```text
psmgr.status       3 entries
workmgr.status     3 entries
```

### Pobranie jednej listy

```bash
niuchaczctl telemetry get psmgr.status
```

Powinno zwrócić:

```text
psmgr.active_count=2
psmgr.total_spawned=2
psmgr.workers_count=2
```

Dla jednego klucza:

```bash
niuchaczctl telemetry get psmgr.active_count
```

Niech skrypt najpierw pobierze pełny JSON, a dopiero na końcu wybierze metrykę. W późniejszej wersji można dodać obsługę filtrowania po stronie daemon-a.

### `watch`

```bash
niuchaczctl telemetry watch psmgr.status
```

Może być realizowany wyłącznie przez skrypt Bash:

```bash
while true; do
    clear
    niuchaczctl telemetry get psmgr.status
    sleep 1
done
```

Nie jest potrzebne implementowanie komendy `watch` po stronie daemon-a. Ułatwia to rozwijanie CLI bez nowych operacji w C.

### Skrypt

Telemetria nie może zależeć od domyślnego użycia polecenia control socket. Można w skrypcie wybrać osobny socket:

```bash
TELEMETRY_SOCKET="/run/niuchacz/telemetry.sock"

if [[ $1 == telemetry ]]; then
    read_unix_socket "$TELEMETRY_SOCKET" "snapshot"
fi
```

Jeśli telemetry socket ma być w pełni read-only, nie powinien interpretować tekstu jako polecenia. Na przykład może ignorować wejście i zawsze zwracać aktualny snapshot.

### Testy etapu 3

- socket telemetrii działa po starcie usługi,
- socket control nadal działa niezależnie od telemetrii,
- błąd telemetrii nie zatrzymuje daemon-a,
- status JSON jest poprawnym JSON,
- pozycje ART są odczytywane przy zmianach telemetry values,
- nazwa listy jest poprawnie filtrowana,
- brak listy zwraca poprawny błąd,
- snapshot nie przekracza limitu bufora,
- telemetry socket ma poprawne uprawnienia,
- watch po przerwaniu Ctrl+C wychodzi bez pozostawienia połączenia.

### Rezultat etapu 3

Po tym etapie działają:

```bash
niuchaczctl telemetry
niuchaczctl telemetry list
niuchaczctl telemetry get psmgr.status
niuchaczctl telemetry watch psmgr.status
```

---

## Etap 4 — SSH i bezpieczeństwo dostępu

### Cel

Udostępnić polecenia tylko autoromklowanym użytkownikom lokalnym i zdalnym przez SSH.

SSH może obsługiwać:

```bash
ssh host niuchaczctl status
ssh host niuchaczctl workers
ssh host niuchaczctl telemetry get psmgr.status
```

### Dostęp lokalny

Praktyczny model:

```text
socket path: /run/niuchacz/control.sock
socket owner: root:niuchacz
socket mode: 0660
runtime dir: 0750 root:niuchacz
```

Grupa `niuchacz` może być użyta dla odczytu administracyjnego. Polecenia zmieniające stan usługi mogą być prowadzone przez systemctl i osobne uprawnienia sudo/polkit.

### Kontrola socketu

Ograniczenia powinny obejmować:

- właściciela i grupę socketu,
- tryb pliku socketu,
- brak innych użytkowników,
- politykę umask procesu,
- odrzucanie nieznanych nazw użytkowników,
- ograniczenie wielkości odpowiedzi i żądania,
- `SO_PEERCRED`, jeśli system ma tę funkcję i aplikacja musi znać UID/GID klienta.

Ważne: Unix socket musi zwrócić błąd bez możliwości zapisania dowolnego tekstu. Nie można traktować nazwy socketu jako mechanizmu autoryzacji samego w sobie.

### SSH z kluczem administracyjnym

```text
restrict,command="/usr/bin/niuchaczctl",no-port-forwarding
  ssh-ed25519 AAAA... niuchacz-admin
```

Opisy opcji:

- `restrict` — odrzucenie dodatkowych funkcji SSH,
- `command=` — wykonanie wyłącznie `niuchaczctl`,
- `no-port-forwarding` — brak przekierowania portów,
- `no-X11-forwarding` — brak przekierowania X11,
- `no-agent-forwarding` — brak przekierowania agenta SSH.

Ten model daje najprostszą politykę: użycie tego klucza wykonuje wyłącznie `niuchaczctl` i jego argumenty.

Wymagane jest także ochronienie pliku authorized_keys i konta administracyjnego zwykłymi mechanizmami systemu.

### `niuchaczctl` przez SSH

SSH przekazuje oryginalne argumenty jako argumenty programu. Przykład:

```bash
ssh host niuchaczctl status
```

Jeśli SSH jest skonfigurowany z `command="/usr/bin/niuchaczctl"`, SSH może przekazać oryginalny argument jako dołączony tekst. Shell zdalny wywoła polecenie, np.:

```text
/usr/bin/niuchaczctl status
```

W skrypcie należy nadal walidować wszystkie argumenty i ograniczyć znaki.

### Bezpieczne ograniczenie dostępu systemd

Jeżeli SSH ma uprawnić do stop/restart/reload, należy użyć dedykowanej reguły sudoers:

```text
niuchacz-admin ALL=(root) /bin/systemctl stop niuchacz
niuchacz-admin ALL=(root) /bin/systemctl restart niuchacz
niuchacz-admin ALL=(root) /bin/systemctl reload niuchacz
```

Nie należy dawać:

```text
niuchacz-admin ALL=(ALL:ALL) ALL
```

Jeśli wrapper `niuchaczctl` jest dostępny jako uproszczony interfejs, jego operacje systemd mogą być wykonywane przez:

```bash
sudo -n /bin/systemctl stop niuchacz
sudo -n /bin/systemctl restart niuchacz
sudo -n /bin/systemctl reload niuchacz
```

### Alternatywa: polkit

Polkit może być użyty dla sesji desktop lub lokalnej sesji administracyjnej. Nie jest jednak potrzebny dla prostego, zdalnego SSH CLI i może być trudniejszy do poprawnego audytowania w środowisku serwerowym.

### Testy etapu 4

- SSH z kluczem administracyjnym odczytuje status,
- SSH bez klucza jest odrzucone,
- klucz ograniczony do `niuchaczctl` nie otwiera powłoki,
- socket nie jest dostępny dla użytkownika spoza grupy,
- telemetria bez uprawnień nie wypuszcza danych,
- polecenie stop działa tylko przez sudo/polkit,
- próba przekazania `status; id` jest odrzucona,
- próba przekazania innego uruchomienia shell-a nie działa,
- odpowiedź nie zawiera danych niezwiązanych z poleceniem.

### Rezultat etapu 4

Po tym etapie działa zdalne, kontrolowane i ograniczone zarządzanie przez SSH:

```bash
ssh host niuchaczctl status
ssh host niuchaczctl workers
ssh host niuchaczctl telemetry get psmgr.status
```

---

## Etap 5 — Integracja poleceń systemd

### Cel

Udostępnić w `niuchaczctl` obsługę cyklu życia usługi:

```bash
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
niuchaczctl is-active
niuchaczctl status-service
```

Wszystkie powinny być operacjami systemd.

### Obecny stan jednostki

Jednostka znajduje się w:

```text
sys/etc/systemd/system/niuchacz.service
```

Obecnie zawiera:

```ini
ExecStart=/usr/bin/niuchacz.out /etc/niuchacz/niuchacz.conf
User=root
ExecReload=/bin/kill -HUP $MAINPID
Restart=on-failure
KillMode=control-group
```

### Problem z `reload`

Aplikacja nie obsługuje obecnie `SIGHUP` w `main.c`.

W tej chwili `systemctl reload niuchacz` wysłałby sygnał `SIGHUP`, który nie jest obsłużony. Domyślnie oznaczałoby to zakończenie procesu i potencjalny restart dzięki `Restart=on-failure`.

Nie należy deklarować reload jako działającą funkcję, dopóki nie zostanie podjęta decyzja o jednym z wariantów:

1. pełne przeładowanie konfiguracji,
2. restart usługi jako zachowanie reload,
3. usunięcie opcji reload z systemd i CLI.

### Wariant A: prawdziwy reload

Zarejestrować `SIGHUP` w `main.c`:

```c
static volatile sig_atomic_t g_reload_requested;

static void i_main_signal_handler(int signo) {
    if (signo == SIGHUP) {
        g_reload_requested = 1;
    } else {
        g_service_active = 0;
    }
}
```

Jednak `config_t` i procesy muszą być chronione przed równoległym odczytem i zapisem.

Reload powinien dotyczyć tylko parametrów, które można aktualizować bezpiecznie w runtime:

- poziom logowania,
- limity monitorowanej konfiguracji,
- rozmiar telemetrii,
- prawdopodobnie osobne parametry policyjne,
- coś, co nie wymaga restartu istniejących wątków i workerów.

Nie powinien być używany do restartowania całego ring buffera bez jasnej implementacji zatrzymania i zmiany kolejki.

### Wariant B: reload jako restart

Można w jednostce systemd zachować:

```ini
ExecReload=/bin/systemctl reload-or-restart niuchacz
```

To nie jest idealne w jednostce w definiowaniu własnego wykonania systemctl.

Lepszą konfiguracją jest prosty wrapper w `niuchaczctl`, który dla reload wykonuje:

```bash
sudo /bin/systemctl restart niuchacz
```

W takim wariancie operacja ma być nazwana `restart`, albo `reload` ma mieć jasno opisane działanie jako restart.

### Wariant C: reload nie dostępny

Jeśli konfiguracja nie może być przeładowana bezpiecznie, należy:

- usunąć/zakomentować `ExecReload`,
- nie implementować `niuchaczctl reload`,
- komunikować użytkownikowi, że dostępny jest tylko restart.

### Operacja stop

```bash
niuchaczctl stop
```

powinna wywołać:

```bash
sudo /bin/systemctl stop niuchacz
```

Daemon powinien obsłużyć `SIGTERM` i przejść przez aktualny graceful teardown:

- `workmgr_destroy()`,
- `psmgr_stop_all_workers()`,
- zamknięcie kolejki,
- zamknięcie telemetry socketu,
- zamknięcie control socketu,
- zamknięcie telemetry managera,
- zwolnienie konfiguracji.

### Operacja restart

```bash
niuchaczctl restart
```

powinna wywołać:

```bash
sudo /bin/systemctl restart niuchacz
```

Nie powinien jej wykonywać proces daemon-a.

### Status usługi

Polecenia odczytu systemd:

```bash
niuchaczctl is-active
niuchaczctl status-service
```

mogą być realizowane bezpośrednio przez systemctl:

```bash
systemctl is-active niuchacz
systemctl status --no-pager --lines=20 niuchacz
```

Do automatyzacji nie należy parsować pełnego outputu `systemctl status`. Lepszy jest prosty `systemctl is-active` lub `systemctl show` z wybieranymi właściwościami:

```bash
systemctl show -p ActiveState -p SubState -p MainPID niuchacz
```

### Testy etapu 5

- `stop` zatrzymuje proces i workery,
- `restart` uruchamia nowy proces,
- `reload` nie działa, dopóki nie zostanie właściwie zaimplementowany,
- `SIGHUP` nie kończy procesu w sposób niezaplanowany,
- worker zostaje zakończony przed zamknięciem kolejki,
- socket zostaje usunięty po shutdown,
- systemd nie uruchamia procesu ponownie po manualnym stop,
- restart zachowuje konfigurację,
- błędy sudo/polkit mają sensowny kod wyjścia,
- użytkownik bez uprawnień nie może zatrzymać usługi.

### Rezultat etapu 5

Po tym etapie działają:

```bash
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
niuchaczctl is-active
niuchaczctl status-service
```

z pełną odpowiedzialnością systemd za cykl życia usługi.

---

## Etap 6 — Operacje runtime, np. skalowanie workerów

### Cel

Umożliwić wykonanie bezpiecznych operacji bez restartu procesu głównego.

Pierwszą kandydatką jest obsługa workerów:

```bash
niuchaczctl workers set 3
niuchaczctl workers start 1
niuchaczctl workers stop 12812
```

### Warianty operacji

Poziomy operacji:

- odczyt stanu,
- zwiększenie liczby workerów,
- ograniczenie liczby workerów,
- zatrzymanie konkretnego worker-a,
- restart konkretnego worker-a,
- dynamiczne przeładowanie konfiguracji bez restartu.

Nie należy implementować ich na jednym etapie. Najpierw należy zamknąć problem skalowania w Work Manager.

### Obecna maksymalna liczba workerów

Work Manager zawiera:

- `g_min_consumers`,
- `g_max_consumers`,
- `g_active_consumers`.

Każdy nowy worker to kontekst z pipeline i process managerem:

```c
WorkContext_t *ctx;
pid_t pid = psmgr_spawn_worker("QUEUE_CONSUMER", i_workmgr_consumer_gate, payload);
```

Do skalowania należy rozdzielić:

- zwiększenie liczby minimalnej i maksymalnej,
- dodanie konkretnego procesu,
- usunięcie konkretnego procesu,
- aktualizację telemetry,
- zwolnienie kontekstu worker-a,
- sprawdzenie, czy worker nie jest ostatnim wymaganym.

### Bezpieczna implementacja

Workerzy mogą być dodawani w głównym procesie w odpowiedzi na control socket.

Przykładowa sekcja API:

```c
int workmgr_scale_workers(int target_count);
int workmgr_start_worker(void);
int workmgr_stop_worker(pid_t pid);
```

Warto rozróżnić:

```text
scale up  -> start worker
scale down -> SIGTERM worker
```

Nie należy od razu wysyłać `SIGKILL`. Worker powinien dostać `SIGTERM` i zamknąć loop queue consumer.

### Ograniczenia

- `target_count >= min_count`,
- `target_count <= max_count`,
- nie przekraczać limitu slotów PSMGR,
- nie usunąć wszystkich workerów,
- używać walidacji liczby i synchronizacji,
- nie powielać workerów po każdym identycznym poleceniu,
- nie skalować podczas shutdownu,
- logować wszystkie operacje zmiany stanu.

### Asynchroniczna kolejka

Jeśli operacja skalowania jest pożądana tylko jako zdarzenie Work Manager, może być wystarczająco odrębna od control socketu:

```text
niuchaczctl workers set 3
  -> control socket
  -> workmgr_scale_workers()
  -> PSMGR start workers
  -> odpowiedź OK
```

Nie trzeba ją wykonywać przez queue work. Skalowanie kontekstu procesów wpływa bezpośrednio na PSMGR i powinno być operacją właściciela procesu.

### Testy etapu 6

- zwiększenie liczby workers z 2 do 3 działa,
- skala poniżej minimum jest odrzucana,
- skala ponad maksimum jest odrzucana,
- zamknięcie konkretnego PID-a działa,
- zamknięcie nieistniejącego PID-a zwraca błędny status,
- worker kończy się i zostaje zwolniony slot,
- kolejne scale resetuje telemetrię poprawnie,
- scale podczas shutdownu jest odrzucany,
- dwa równoległe scale nie zwiększają liczby nieskończonej,
- queue nie zostaje uszkodzona podczas zmian poola.

### Rezultat etapu 6

Po tym etapie działają operacje runtime:

```bash
niuchaczctl workers set 3
niuchaczctl workers stop <pid>
niuchaczctl workers restart <pid>
```

bez restartu całego daemon-a.

---

## Etap 7 — JSON i integracja z automatyzacją

### Cel

Umożliwić łatwe przetwarzanie odpowiedzi przez skrypty, prompty, monitoring i narzędzia DevOps.

```bash
niuchaczctl status --json
niuchaczctl workers --json
niuchaczctl telemetry --json
```

### Rekomendowany format statusu

```json
{
  "ok": true,
  "command": "status",
  "daemon": {
    "state": "running",
    "pid": 1234
  },
  "workers": {
    "active": 2,
    "minimum": 2,
    "maximum": 4
  },
  "ring_buffer": {
    "bytes": 536870912
  },
  "telemetry": {
    "available": true,
    "socket": "/run/niuchacz/telemetry.sock"
  }
}
```

### Rekomendowany format workers

```json
{
  "ok": true,
  "command": "workers",
  "active": 2,
  "workers": [
    {
      "slot": 0,
      "pid": 12812,
      "name": "QUEUE_CONSUMER",
      "state": "active"
    },
    {
      "slot": 1,
      "pid": 12813,
      "name": "QUEUE_CONSUMER",
      "state": "active"
    }
  ]
}
```

### Rekomendowany format błędu

```json
{
  "ok": false,
  "error": "UNKNOWN_COMMAND",
  "message": "Unknown niuchaczctl command"
}
```

### Zadania skryptowe

Bash klient może używać narzędzia `python3`, `jq` albo własnego parsera JSON. `jq` nie powinno być wymagane dla podstawowego działania. Proponowana zależność:

- podstawowy tekst działa bez `jq`,
- `--json` działa bez walidacji przez `jq`,
- opcjonalne filtrowanie przez `jq` jest osobnym elementem skryptu.

### Integracja z monitoringiem

JSON może być pobierany przez:

- Nagios/Icinga,
- Prometheus textcollector,
- własne cron joby,
- Ansible,
- SSH automation,
- systemowe skrypty rozliczające,
- alerty systemd/journald.

Nie jest potrzebny osobny serwer HTTP na tym etapie.

### Kody wyjścia

Rekomendowane kody:

| Kod | Znaczenie |
|---:|---|
| 0 | sukces |
| 1 | błąd operacyjny / daemon lub socket niedostępny |
| 2 | błąd składni lub argumentów |
| 3 | nieznana komenda lub brak zasobu |
| 4 | odmowa uprawnień |
| 5 | odpowiedź daemon-a jest niepoprawna |

### Testy etapu 7

- wszystkie odpowiedzi JSON są poprawne syntaktycznie,
- nazwy i wartości są zawsze escapowane,
- brak metryk nie generuje niepoprawnego JSON,
- odpowiedzi tekstowe nie są mieszaną postacią JSON i tekstu,
- błąd ma stałą strukturę,
- opcja `--json` działa na wszystkich poleceniach odczytowych,
- automatyka może sprawdzić kod wyjścia bez parsowania błędu,
- skrypt działa bez `jq` w trybie tekstowym.

### Rezultat etapu 7

Po tym etapie system jest gotowy do:

- prostych skryptów Bash,
- automatyzacji Ansible,
- SSH batch operations,
- monitorowania,
- eksportu do narzędzi zewnętrznych.

---

## Etap 8 — Audyt i logowanie

### Cel

Zarejestrować aktywności administracyjne i operacje w logu systemd/journald.

Log powinien zawierać:

- operację,
- identyfikator użytkownika,
- UID i GID, jeśli dostępne,
- czas,
- wynik operacji,
- nazwy modyfikowanych zasobów,
- czytelny komunikat o błędzie,
- żądany i faktyczny stan,
- identyfikator sesji.

Przykładowe wpisy:

```text
[CONTROL] user uid=1000 gid=1000 command=workers status=success
[CONTROL] unknown command received status=rejected
[CONTROL] socket request too long status=rejected
[CONTROL] telemetry snapshot requested status=success
```

### Ōgraniczenia

Nie należy logować:

- payloadów z poufnymi danymi,
- treści błędów o wrażliwej konfiguracji,
- pełnego outputu metryk, jeśli zawiera informacje bezpieczeństwa,
- bezpośrednich sekretów.

### Audyt systemd

Do operacji systemd należy logować wynik `systemctl`:

```bash
journalctl -u niuchacz
```

A sam skrypt może używać `logger` dla operacji administracyjnych:

```bash
logger -t niuchaczctl "user=${USER:-unknown} action=status result=success"
```

Ten etap powinien być wdrożony po ustabilizowaniu transportu i uprawnień.

### Testy etapu 8

- próba odczytu jest rejestrowana,
- próba błędnej operacji jest rejestrowana,
- odmowa uprawnień jest rejestrowana,
- nie są logowane poufne argumenty,
- wpisy są czytelne w journalctl,
- UID i GID są poprawne,
- zapis logu nie zatrzymuje control socketu.

### Rezultat etapu 8

Po tym etapie administracja posiada historię operacji i możliwość korelacji zdarzeń z jednostką systemd.

---

# Proponowany minimalny pakiet wdrożeniowy

Najlepsza wersja startowa to Etapy 1–5 bez Etapu 6:

1. Unix control socket,
2. Bash `/usr/bin/niuchaczctl`,
3. polecenia `ping`, `status`, `workers`, `workmgr`,
4. osobny telemetry socket,
5. SSH z ograniczonym kluczem,
6. `stop`, `restart` i `is-active/status-service` przez systemctl,
7. operacja `reload` dopiero po decyzji o realnym przeładowaniu lub restart-like reload,
8. JSON jako opcjonalny format,
9. skalowanie workerów dopiero później.

Nie należy wchodzić od razu na Etap 6. Dynamiczne skalowanie musi mieć osobną implementację snapshotów i synchronizację stanu PSMGR.

## Wariant minimalny

```text
niuchaczctl ping
niuchaczctl status
niuchaczctl workers
niuchaczctl telemetry
niuchaczctl stop
niuchaczctl restart
niuchaczctl is-active
```

## Wariant pełny

```text
niuchaczctl ping
niuchaczctl status [--json]
niuchaczctl workers [--json]
niuchaczctl workmgr [--json]
niuchaczctl telemetry [list|get|watch] [--json]
niuchaczctl workers set <count>
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
niuchaczctl is-active
niuchaczctl status-service
```

# Konwencje skryptu `/usr/bin/niuchaczctl`

## Pozycjonowanie pliku

Rekomendowana instalacja:

```text
/usr/bin/niuchaczctl
```

Alternatywnie pakiet może instalować go do:

```text
/usr/local/bin/niuchaczctl
```

a pozostawić ścieżkę w `/usr/bin` jako symlink administracyjny. Ujednolicenie `/usr/bin` jest prostsze dla SSH `authorized_keys` z `command=`.

## Zależności

Początkowo wymagane:

- Bash,
- narzędzie do połączenia Unix socket, np. `socat`,
- `systemctl` dla operacji systemd,
- opcjonalnie `jq` dla `--json`,
- opcjonalnie `sudo` lub polkit dla operacji systemd.

Preferowane jest rejestrowanie braku narzędzia jako czytelnego błędu, np.:

```text
missing dependency: socat or nc -U
```

## Kodowanie odpowiedzi

Skrypt powinien rozpoznawać:

```text
OK
ERROR
UNKNOWN_COMMAND
INVALID_ARGUMENT
PERMISSION_DENIED
SERVICE_NOT_READY
INTERNAL_ERROR
```

Odpowiedź daemon-a może mieć pierwszy wiersz statusu:

```text
OK
status fields...
```

lub:

```json
{
  "ok": true,
  "result": {}
}
```

Nie należy mieszać obu formatów w jednym wyniku, chyba że do obsługi jest osobny tryb tekstowy i osobny JSON.

## Kod wyjścia skryptu

Przykładowa tabela:

| Sytuacja | Kod |
|---|---:|
| sukces | 0 |
| dostępne narzędzie nie działa | 1 |
| zła składnia CLI | 2 |
| socket lub daemon niedostępny | 3 |
| brak uprawnień | 4 |
| błędny wynik daemon-a | 5 |

## Bezpieczeństwo skryptu

Skrypt musi:

- odrzucać nieznane polecenia,
- ograniczać liczbę argumentów,
- sprawdzać argumenty liczbowe,
- nie wykonywać zmiennych użytkownika jako kodu powłoki,
- cytować wszystkie zmienne przekazywane do zewnętrznych narzędzi,
- używać ścieżek absolutnych dla `systemctl`,
- sprawdzać, czy dostępny socket jest rzeczywiście socketem, a nie zwykłym plikiem,
- nie usuwać starych socketów na własną rękę,
- nie tworzyć socketu po stronie klienta.

## Niebezpieczne przykłady

Należy unikać konstrukcji:

```bash
# Nie: wykonanie wejścia jako komendy
$* 

# Nie: przekazanie ciągu bez walidacji
sh -c "$ARG"

# Nie: operowanie na pochodzeniu użytkownika
rm -f /run/niuchacz/control.sock
```

## Proponowane inicjalizacyjne ustawienie systemd

```ini
[Service]
RuntimeDirectory=niuchacz
RuntimeDirectoryMode=0750
ExecStart=/usr/bin/niuchacz.out /etc/niuchacz/niuchacz.conf
ExecReload=/bin/kill -HUP $MAINPID
Restart=on-failure
KillMode=control-group
```

Przed wdrożeniem pełnego reload należy zmienić obsługę `SIGHUP` albo usunąć `ExecReload`.

## Kolejność rekomendowanych decyzji

Przed implementacją należy odpowiedzieć na kilka pytań:

1. Czy control socket powinien mieć jeden protokół tekstowy, czy od razu JSON?
2. Czy telemetria ma być dostępna przez osobny socket, czy tylko przez control socket?
3. Czy `niuchaczctl telemetry` ma być odczytem pełnego snapshotu, czy filtratem po liście?
4. Czy reload ma oznaczać rzeczywiste przeładowanie konfiguracji, czy restart przez systemd?
5. Czy skalowanie workerów ma być dostępne od początku, czy dopiero po stabilizacji statusu?
6. Czy autoryzacja SSH ma być oparta na dedykowanej grupie, osobnym użytkowniku, czy obu rozwiązaniach?
7. Czy JSON jest wymagany od pierwszego etapu, czy tylko jako opcja późniejsza?

Najbardziej prawdopodobny plan startowy:

- Etap 1: `ping`,
- Etap 2: `status` i `workers`,
- Etap 3: `telemetry`,
- Etap 4: SSH i uprawnienia,
- Etap 5: systemd wrappers,
- Etap 7: JSON,
- Etap 6: skalowanie po stabilizacji podstawowego API,
- Etap 8: audyt po wdrożeniu operacji runtime.
