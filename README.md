# caffeinate für Linux und Windows

Version 0.4.0.0

Nachbau von macOS-`caffeinate(8)` in C. Parameter und Verhalten folgen Apples
Quellcode (PowerManagement/caffeinate), sodass man zwischen Mac, Linux und Windows
keinen Unterschied merkt.

Für Linux eine C-Datei samt kleinem Header (`caffeinate.c`, `caffeinate.h`), die außer der libc
nichts braucht. Statisch gelinkt
läuft das Binary auf jeder Distribution, ohne dass etwas installiert werden muss.
Die Windows-Fassung wird mit zig zu einer einzelnen `.exe` gebaut, siehe
[Windows](#windows).

**Unter Windows und noch nie ein Kommandozeilenprogramm installiert?** Dann direkt zu
[Erste Schritte unter Windows 11](#erste-schritte-unter-windows-11).

```
caffeinate [-dilsu] [-t timeout] [-w Process ID] [command arguments...]
```

## Benutzung

```sh
caffeinate                 # kein Ruhezustand, bis Strg+C
caffeinate -t 3600         # eine Stunde lang, Strg+C beendet vorher
caffeinate -d              # auch der Bildschirm bleibt an
caffeinate -i make         # solange make läuft
caffeinate -w 4711         # bis Prozess 4711 endet
caffeinate -l              # Notebook zuklappen erlaubt
caffeinate -l make         # zugeklappt weiterbauen, solange make läuft
caffeinate --help          # Anleitung: was jede Option sperrt (auch -h)
```

**Beenden:** Strg+C im Terminal, in dem caffeinate läuft. Alle Sperren sind dann weg.

**Ohne Argumente** verhält sich caffeinate wie auf dem Mac: Es gilt `-i`. Wer es so an einem Terminal
startet, bekommt zusätzlich die Anleitung zu sehen. In Skripten und Diensten bleibt es still.

### Was sperrt was?

Die Tabelle gilt für Linux. Unter Windows bleibt der Standby, den man selbst verlangt, immer möglich,
siehe [Windows](#windows).

| Aufruf | Ruhezustand bei Leerlauf | Bildschirm bleibt an | Deckel zuklappen | Gilt |
|---|---|---|---|---|
| `caffeinate` / `-i` | gesperrt | nein | nein | Netz und Akku |
| `-d` | gesperrt | ja | nein | Netz und Akku |
| `-s` | gesperrt, auch der verlangte | nein | nicht sicher | nur Netz |
| `-l` | gesperrt, auch der verlangte | nein | gesperrt | Netz und Akku (bis 5 %) |
| `-di` | gesperrt | ja | nein | Netz und Akku |
| `-il` | gesperrt, auch der verlangte | nein | gesperrt | Netz und Akku (bis 5 %) |
| `-dil` | gesperrt, auch der verlangte | ja | gesperrt | Netz und Akku (bis 5 %) |

Nie gesperrt werden Herunterfahren, Neustart, Abmelden und das Sperren des Bildschirms von Hand.
Für zugeklapptes Arbeiten ist `-il` richtig, `-d` kostet dort nur Strom.

### Mit zugeklapptem Deckel weiterarbeiten (`-l`)

Dieser Abschnitt beschreibt Linux, für Windows siehe [Zuklappen unter Windows](#zuklappen-unter-windows--l).

`-l` gibt es bei Apple nicht. Solange caffeinate läuft, geht der Rechner beim Zuklappen nicht in den
Ruhezustand, **am Netzteil wie im Akkubetrieb** (dort bis 5 % Ladung, siehe unten). Dabei gilt:

- Auch der Standby aus dem Menü wird abgelehnt, bis caffeinate endet.
- KDE fordert beim Zuklappen weiterhin den Standby an, wenn die Energieeinstellungen ihn vorsehen.
  logind lehnt ab, der Rechner läuft weiter. (Mit systemd vor Version 257 kann stattdessen eine
  Passwortabfrage für den Standby erscheinen, sichtbar beim Aufklappen: abbrechen.)
- Ein zugeklapptes Notebook unter Last gehört nicht in die Tasche: Es wird heiß.
- Im Akkubetrieb entlädt sich der Akku weiter.
- Endet caffeinate bei geschlossenem Deckel, holt der Rechner den Ruhezustand nicht von selbst nach.
  Es gilt dann die Leerlauf-Einstellung des Desktops.

#### Stromausfall und leerer Akku

Fällt der Strom aus, läuft ein Notebook am Akku weiter, und es gilt das Akkuprofil des Desktops.
**KDE führt beim Wechsel auf Akku die Deckel-Aktion erneut aus, auch wenn der Deckel schon zu ist.**
Sieht das Akkuprofil dabei Standby vor (Voreinstellung), geht ein Notebook ohne Sperre sofort schlafen.
Dasselbe passiert beim Wechsel ins Profil „Akku schwach“ und wenn mit dem Strom ein externer Monitor
ausgeht.

| Läuft beim Stromausfall | Zugeklapptes Notebook |
|---|---|
| `-l` | arbeitet weiter |
| nichts, `-i`, `-d` | Standby |
| `-s` | nicht verlässlich: `-s` gilt nur am Netz und gibt seine Sperre binnen 5 Sekunden auf |

**Ist der Akku fast leer (5 % und weniger), gibt `-l` die Sperre frei** und sagt das auf stderr. So kann
sich das System sichern: KDE legt es in den Ruhezustand oder Standby, UPower schaltet es bei 2 % aus oder
legt es in den Ruhezustand auf Platte. Mit Netzteil oder mehr Ladung nimmt caffeinate die Sperre wieder.
Das ist nötig: systemd weist seit Version 257 auch root ab, solange eine solche Sperre gilt. UPower vor
1.91.2 (etwa Debian 13) könnte den Rechner dann nicht in den Ruhezustand auf Platte legen, und der Akku
liefe leer.

Auf einem Rechner ohne Desktop und ohne UPower fährt bei leerem Akku nichts von selbst herunter, mit
oder ohne caffeinate.

## Installieren

### Fertiges Binary

Statisch gelinkt (musl), für x86_64 und aarch64. Es läuft auf jeder Distribution:

```sh
curl -fLo caffeinate https://github.com/azikal1973/caffeinate/releases/latest/download/caffeinate-$(uname -m)-linux
chmod +x caffeinate
sudo mv caffeinate /usr/local/bin/    # oder nach ~/.local/bin
```

### Selbst bauen

Gebraucht werden nur ein C-Compiler und make, keine Bibliotheken und kein pkg-config.

```sh
make
sudo make install PREFIX=/usr/local   # systemweit: /usr/local/bin + Manpage
make install                          # nur für dich: ~/.local/bin
```

Ohne make geht es auch: `cc -O2 -o caffeinate caffeinate.c`

Erst `make` als normaler Nutzer, dann `sudo make install`, sonst gehört das Binary im Projektordner root.
Eine laufende Instanz stört die Installation nicht. Sie arbeitet mit der alten Datei weiter, bis sie neu
gestartet wird.

```sh
make static                           # statisches Binary, am besten mit musl (z. B. unter Alpine)
make test                             # Smoke-, D-Bus- und X11-Test
make asan                             # Build mit Address/UB/LeakSanitizer
```

Mit glibc statisch gelinkt, verlangt das Binary mindestens den Kernel, für den die glibc der
Distribution gebaut wurde. Mit musl gibt es diese Grenze nicht, deshalb entstehen die Binaries der
Releases unter Alpine.

Gebaut wird mit PIE, vollem RELRO, `_FORTIFY_SOURCE` und, wo der Compiler ihn kennt, dem
Stack-Protector. Wer `CFLAGS` und `LDFLAGS` selbst setzt (Distro-Pakete), bestimmt das selbst.

### NixOS

Ein fremdes, dynamisch gelinktes Binary startet auf NixOS nicht, das statische aus den Releases
schon. Als Paket gibt es caffeinate über das Flake dieses Repos:

```sh
nix run github:azikal1973/caffeinate -- -i make     # einmalig ausführen
nix profile install github:azikal1973/caffeinate    # für dich installieren
```

In der Systemkonfiguration: `inputs.caffeinate.url = "github:azikal1973/caffeinate";` und dann
`environment.systemPackages = [ inputs.caffeinate.packages.${pkgs.stdenv.hostPlatform.system}.default ];`.
Ohne Flakes geht `pkgs.callPackage ./package.nix { }`. `packages.static` ist die statisch gelinkte
Variante, `nix develop -c make test` baut und testet mit allem, was die Tests brauchen.

Ohne Desktop (TTY, SSH) und unter Fenstermanagern ohne eigenen Energiedienst hält logind die Sperre.
logind fragt dafür polkit, und ohne polkit lehnt es jeden außer root ab. Die Desktop-Module von NixOS
schalten polkit ein, eine schlanke Konfiguration braucht `security.polkit.enable = true;`.

### Void Linux

```sh
sudo xbps-install -S gcc make
make && sudo make install PREFIX=/usr/local
```

Das fertige Binary läuft unter glibc und musl. Für die Sperren bei elogind müssen die Dienste `dbus`
und `elogind` laufen und das Paket `polkit` installiert sein (D-Bus startet polkitd bei Bedarf). Ohne
polkit lehnt elogind jeden außer root ab, caffeinate meldet dann
`Permission denied (polkit fehlt oder erlaubt die Sperre nicht)`.

## Linux-Umsetzung

| Flag | macOS-Assertion | Linux |
|---|---|---|
| `-i` | PreventUserIdleSystemSleep (Standard) | `org.freedesktop.PowerManagement.Inhibit` (KDE, XFCE), sonst `org.gnome.SessionManager` (Flag suspend) |
| `-d` | PreventUserIdleDisplaySleep | `org.freedesktop.ScreenSaver.Inhibit`, auf XFCE xfce4-power-manager, sonst `org.gnome.SessionManager` (Flag idle) |
| `-s` | PreventSystemSleep (nur am Netzteil) | logind-Inhibitor `sleep`, nur am Netz |
| `-l` | (nicht bei Apple) | logind-Inhibitor `sleep:handle-lid-switch`, am Netz und im Akkubetrieb bis 5 % |
| `-u` | UserIsActive (Standard-Timeout 5 s) | `ScreenSaver.SimulateUserActivity` + wie `-d` |
| `-m` | PreventDiskIdle | kein Gegenstück, ohne Wirkung |

Ohne Session-Bus (TTY, SSH) oder ohne passenden Desktop-Dienst fallen `-i`, `-d` und `-u` auf den
logind-Inhibitor `idle` zurück. Desktop-Dienste werden nie per D-Bus-Aktivierung gestartet, es werden
nur laufende genutzt.

In einer X11-Sitzung setzen `-d` und `-u` zusätzlich den Bildschirmschoner und DPMS des X-Servers aus
(Erweiterung MIT-SCREEN-SAVER). Das wirkt auch ganz ohne Desktop-Dienst, etwa unter i3, dwm oder bspwm,
und endet mit der Sperre. `-u` beendet dabei einen laufenden Bildschirmschoner und schaltet den
Bildschirm ein. Programme, die dem Bildschirmschoner des Servers folgen (xss-lock), bleiben damit
ebenfalls ruhig. Programme, die die Leerlaufzeit selbst messen (xautolock, xidlehook, xscreensaver),
bemerken davon nichts. Unter Wayland wird der X-Server nicht benutzt.

Startet ein Desktop-Dienst neu (etwa PowerDevil nach einem Absturz), ist die Sperre dort verloren.
caffeinate bemerkt das und legt sie neu an. Solange der Dienst fehlt, hält logind eine Ersatzsperre.
Dasselbe gilt, wenn der Dienst erst nach caffeinate startet oder der Session-Bus endet. Lässt sich
eine verlorene Sperre nirgends ersetzen, meldet caffeinate das auf stderr, läuft weiter, versucht es
jede Minute erneut und meldet auch, wenn die Sperre wieder da ist.

Ob der Rechner am Netz hängt, entscheidet `-s` wie systemd: Eine Stromquelle meldet `online`, oder
kein Akku entlädt sich. Ein USB-C-Port, der selbst ein Gerät speist, zählt nicht als Stromquelle. Der
Status wird alle 5 Sekunden geprüft.

D-Bus und X11 spricht caffeinate direkt auf dem Socket, libdbus und Xlib werden nicht gebraucht.

## Verhalten wie auf macOS

Wo Apples Manpage und Apples Code sich widersprechen, folgt dieser Nachbau dem Code:

- Ohne Assertion-Flag gilt `-i`.
- `-h` und `--help` geben die Usage und darunter eine Anleitung aus (Exit 0), Apple nur die Usage.
  Ganz ohne Argumente erscheint die Anleitung an einem Terminal ebenfalls. Beides ist eine Zugabe
  dieses Nachbaus, ebenso `-l`.
- `-t` und `-w` werden mit `strtol(…, 0)` gelesen: `0x10` = 16, `10abc` = 10, `abc` = Fehler.
- `-t 0` heißt „kein Timeout“.
- `-t` mit command: Die Sperren enden nach dem Timeout, das command läuft weiter. Die Manpage sagt dagegen „ignoriert“.
- `-u` ohne `-t`: Die Sperre endet nach 5 s, caffeinate läuft aber weiter, bis es beendet wird.
- `-w` mit nicht existierender PID beendet sofort. `-w` wird ignoriert, wenn ein command angegeben ist.
- Mit command wird caffeinate per exec selbst zum command. PID, Exit-Status und Signale sind die des commands. Ein Hilfsprozess hält die Sperren, ignoriert SIGINT und SIGQUIT und endet mit dem command.
- Ignorierte Signale bleiben ignoriert: `nohup caffeinate …` übersteht das Schließen des Terminals.
- Schlägt `fork` fehl, läuft das command trotzdem, nur ohne Sperren.
- Lässt sich eine Sperre nicht anlegen: `Failed to create <Typ> assertion`, Exit 1. Davor steht eine Zeile mit dem Grund.
- Die Meldungen sind im BSD-Wortlaut: `illegal option -- x`, `option requires an argument -- t`.

## Desktops und Systeme

| Umgebung | Status |
|---|---|
| KDE Plasma | getestet; PowerDevil setzt eine Sperre erst 5 s nach der Anforderung durch |
| GNOME, Cinnamon, MATE | über `org.gnome.SessionManager`; `-d` unter GNOME und Cinnamon über den ScreenSaver-Proxy des settings-daemon. Dort nimmt `-d` zusätzlich die Sperre von `-i`: Bei gesperrtem Bildschirm ginge GNOME sonst in den Ruhezustand. Geprüft mit dem echten `gnome-session` 48 (Debian 13), Cinnamon und MATE gegen Mock-Dienste |
| XFCE | über xfce4-power-manager, auch wenn er erst später startet; ohne ihn der Bildschirmschoner. Dort hält auch `-i` den Bildschirm an. xfce4-power-manager ist echt geprüft (Debian 13), der Bildschirmschoner gegen Mock-Dienst |
| i3, dwm, bspwm, Openbox … (X11 ohne Desktop-Dienst) | `-d` und `-u` über den X-Server (gegen Xvfb getestet), `-i` über logind |
| Hyprland (hypridle) | über ScreenSaver-D-Bus bzw. logind |
| sway, river, niri … (swayidle ab 1.7) | über logind `idle`, sofern swayidle mit logind verbunden ist (eines von `before-sleep`, `after-resume`, `lock`, `unlock`, `idlehint` konfiguriert) |
| TTY / SSH, Server ohne Oberfläche | logind `idle`, `sleep` bzw. `sleep:handle-lid-switch`; das wirkt auf logind selbst und auf Dienste, die dessen Sperren beachten. Verweigerte Sperren: siehe [Rechte](#rechte-passwort-und-sudo). Geprüft mit echtem logind, polkit und sudo (Debian 13), auch ohne und mit hängendem polkit |
| systemd oder elogind | beide (Artix, Devuan, Void, Alpine, Gentoo/OpenRC) |
| ohne logind | ConsoleKit2, gleiche Schnittstelle (gegen Mock-Dienst getestet) |
| glibc oder musl | beide |
| Architektur | beliebig; x86_64 und aarch64 laufen mit allen Tests in der CI, big-endian (s390x, mips, ppc64) wurde unter qemu geprüft |
| Container, User-Namespace | Anmeldung am Bus auch mit abweichender uid |
| Kernel | vorausgesetzt wird nichts, was neuer ist als 2.6.27; pidfd (ab 5.3) wird genutzt, wo vorhanden, sonst PDEATHSIG und Polling (auf so alten Kerneln nicht getestet) |

`-u` weckt den Bildschirm dort, wo `SimulateUserActivity` existiert (KDE, xfce4-screensaver), und in
X11-Sitzungen über den X-Server. Unter GNOME auf Wayland wirkt es nur als Display-Sperre.

`-s` braucht die Erlaubnis von logind (polkit-Aktion `org.freedesktop.login1.inhibit-block-sleep`). In
der Standardeinstellung haben sie root und Nutzer mit lokaler Sitzung. Die `idle`-Sperre von `-i`, `-d`
und `-u` darf jeder anlegen, solange polkit überhaupt läuft.

`-l` braucht zusätzlich `org.freedesktop.login1.inhibit-handle-lid-switch`, in der Standardeinstellung
nur für lokale Sitzungen. Beide Teile der Sperre sind nötig. Ein Desktop, der den Deckel selbst
auswertet (KDE), bittet logind um den Ruhezustand und wird an `sleep` abgewiesen. Ohne so einen
Desktop wertet logind den Deckel selbst aus und beachtet dabei nur `handle-lid-switch`.

`-l` hängt an keinem Desktop: Unter KDE, GNOME, XFCE, jedem Fenstermanager und auf einem Server ohne
Oberfläche ist es dieselbe Sperre bei logind.

Die `idle`-Sperre bei logind beachten nicht alle: Steht ein Rechner am GNOME-Anmeldebildschirm, legt
ihn dessen Energieverwaltung trotzdem schlafen. Wer dort über SSH arbeitet, braucht `-s`.

## Rechte: Passwort und sudo

**In der eigenen Sitzung am Rechner braucht caffeinate keine Rechte**, weder `sudo` noch ein Passwort.

**Wird eine Sperre verweigert** (`-l` oder `-s` über SSH, jede Sperre auf einem Server ohne polkit) und
sitzt jemand am Terminal, fragt caffeinate über `sudo` nach dem Passwort, ohne `sudo` über `doas`:

- Ohne command übernimmt `sudo` den ganzen Lauf.
- **Mit command läuft das command unter deinem Nutzer**, nicht als root. Ein zweites caffeinate hält
  als root die Sperren, bis das command endet. Es hält sie, bevor das command beginnt.
- Falsches Passwort: Das command läuft trotzdem, ohne die Sperre, und die Meldung nennt sie.
- Ein- und Ausgabe des commands dürfen Pipes sein (`tar c . | caffeinate -l gzip > x.tgz`): Das
  Passwort liest `sudo` direkt vom Terminal, von den Daten nimmt es nichts.
- Ohne Terminal (cron, Dienst), mit umgeleiteter Fehlerausgabe und als Hintergrundjob wird nicht
  gefragt: `Failed to create … assertion`, Exit 1.

**Selbst mit `sudo` gestartet** tut caffeinate dasselbe wie ohne: Die Desktop-Dienste fragt es als der
Nutzer, der `sudo` aufgerufen hat (ebenso bei `su`, `doas` und `pkexec`), damit etwa `-i` den
Bildschirm nicht anhält. Ein command läuft dann allerdings als root, wie bei jedem `sudo`-Aufruf.

`sudo` sucht Programme nicht in `~/.local/bin`. Wer `sudo caffeinate` tippen will, installiert
systemweit: `sudo make install PREFIX=/usr/local`.

## Ohne caffeinate: Bordmittel

Linux bringt Werkzeuge mit, die dieselben Sperren anlegen. Auf einem einzelnen Rechner reichen sie oft
aus. caffeinate fasst sie unter einer Befehlszeile zusammen, die auf jedem Desktop und auf dem Mac
gleich ist.

### Sperre, solange ein Befehl läuft

```sh
# systemd; unter elogind heißt das Programm elogind-inhibit
systemd-inhibit --what=idle make                           # die Sperre von caffeinate -i ohne Desktop
systemd-inhibit --what=sleep make                          # wie caffeinate -s, aber auch im Akkubetrieb
systemd-inhibit --what=sleep:handle-lid-switch make        # wie caffeinate -l
systemd-inhibit --what=idle sleep infinity                 # ohne Befehl, bis Strg+C
systemd-inhibit --what=idle sleep 3600                     # wie -t 3600
systemd-inhibit --what=idle tail --pid=4711 -f /dev/null   # wie -w 4711 (GNU tail)
systemd-inhibit --list                                     # zeigt alle Sperren bei logind

# KDE Plasma
kde-inhibit --power make                                   # wie caffeinate -i
kde-inhibit --screenSaver make                             # wie caffeinate -d

# GNOME; unter MATE mate-session-inhibit mit denselben Werten für --inhibit
gnome-session-inhibit --inhibit suspend make               # wie caffeinate -i
gnome-session-inhibit --inhibit idle make                  # wie caffeinate -d
gnome-session-inhibit --inhibit-only                       # ohne Befehl, bis Strg+C
```

Diese Sperren enden wie die von caffeinate mit dem Prozess. Drei Dinge sollte man wissen:

- `--what=idle` wirkt nicht überall gleich. Die Sperre gilt bei logind. KDE behandelt sie wie eine
  Sperre von `-d`, dort bleibt also auch der Bildschirm an; mit `--what=sleep` darf er wie bei `-i`
  abschalten (geprüft mit Plasma 6.7). GNOME beachtet sie am Anmeldebildschirm nicht, siehe oben. Auf
  einem Desktop ist dessen eigenes Werkzeug die sichere Wahl.
- `kde-inhibit` gibt den Exit-Status des Befehls nicht weiter, es endet immer mit 0 (kde-cli-tools 6.7).
  `systemd-inhibit` reicht ihn durch.
- Ein einzelner D-Bus-Aufruf hält nichts. `busctl call`, `gdbus call`, `dbus-send` und `qdbus` bekommen
  zwar ein Cookie zurück, die Sperre hängt aber an der Verbindung des Aufrufers und ist weg, sobald das
  Werkzeug endet (unter KDE mit `busctl` und `gdbus` geprüft).

### Nutzer als aktiv melden

```sh
xdg-screensaver reset                # meldet dem Bildschirmschoner Aktivität, wie caffeinate -u
xset s reset; xset dpms force on     # X11: dasselbe direkt beim X-Server, Bildschirm einschalten
```

### Schalter statt Sperre

Diese Einstellungen hängen an keinem Prozess. Sie gelten, bis man sie zurücknimmt, auch wenn das Skript
dazwischen abbricht.

```sh
xset s off -dpms                     # X11: Bildschirmschoner und DPMS aus, gilt bis zum Abmelden
xset s on +dpms                      # und wieder an
setterm --blank=0 --powerdown=0      # Textkonsole: der Bildschirm bleibt an

# XFCE: Präsentationsmodus von xfce4-power-manager, zurück mit -s false
xfconf-query -c xfce4-power-manager -p /xfce4-power-manager/presentation-mode -n -t bool -s true

# gar kein Ruhezustand mehr, auch kein ausdrücklich angeforderter; zurück mit unmask
sudo systemctl mask sleep.target suspend.target hibernate.target hybrid-sleep.target
```

Soll der Rechner nie von selbst schlafen, gehört das in die Energieeinstellungen des Desktops oder in
`/etc/systemd/logind.conf` (`IdleAction`, `HandleLidSwitch`).

### Was caffeinate dem hinzufügt

caffeinate nimmt einem die Wahl des Werkzeugs ab: Es fragt den Dienst, der auf dem laufenden Desktop
zuständig ist, und nimmt logind, wenn keiner da ist. Dazu kommen `-t` neben einem command, `-w`, `-s`
nur am Netzteil, `-l` für den Deckel und das Neuanlegen der Sperre, wenn der Dienst neu startet. Skripte laufen unverändert
auf dem Mac.

## Windows

Windows 10 und 11, x64 und ARM64. Die Optionen sind dieselben, dazu kommt `-r`:

```
caffeinate [-dilrsu] [-t timeout] [-w Process ID] [command arguments...]
```

```powershell
caffeinate                     # kein Standby, bis Strg+C
caffeinate -r                  # dazu kein Neustart durch Windows Update (fragt nach Administratorrechten)
caffeinate -l                  # weiterarbeiten, auch bei zugeklapptem Notebook
caffeinate -d -t 3600          # eine Stunde lang bleibt auch der Bildschirm an
caffeinate npm run build       # solange der Befehl läuft; npm.cmd wird über PATHEXT gefunden
caffeinate -w 4712             # bis Prozess 4712 endet
```

Damit Terminals ungestört weiterlaufen, bis man sie selbst beendet, reicht `caffeinate -r`; Windows
fragt dabei nach Administratorrechten. Der Rechner geht nicht von selbst in den Standby, und
Windows Update startet ihn nicht neu. Strg+C oder das Schließen des Fensters beenden caffeinate,
danach gilt alles wieder wie vorher.

### Erste Schritte unter Windows 11

Diese Anleitung setzt nichts voraus. Unter Windows 10 sind die Schritte dieselben, nur einige Menüs
und Fenster sehen anders aus.

Was Windows in den Einstellungen „Energiesparmodus“ (in älteren Versionen „Ruhezustand“) und im
Startmenü „Energie sparen“ nennt, heißt hier Standby.

#### 1. Ein Terminal öffnen

caffeinate hat kein Fenster mit Schaltflächen, es läuft in einem Terminal. Rechtsklick auf den
Start-Knopf (oder Windows-Taste + X) und **Terminal** wählen (unter Windows 10 „Windows
PowerShell“). Es öffnet sich ein Fenster mit
PowerShell, in das man Befehle tippt und mit Enter abschickt. Eingefügt wird mit Strg+V oder einem
Rechtsklick. Fragt das Terminal beim Einfügen mehrerer Zeilen nach, „Trotzdem einfügen“ wählen.

Ein normales Terminal genügt, auch für `-r`: caffeinate lässt Windows dann selbst nach den Rechten
fragen. Wer lieber gleich ein **Terminal (Administrator)** öffnet, findet es im selben Menü. Windows fragt „Möchten Sie
zulassen, dass durch diese App Änderungen an Ihrem Gerät vorgenommen werden?“, darauf „Ja“. Der
Titel des Fensters beginnt dann mit „Administrator:“.

#### 2. Installieren

Diese Befehle in ein normales Terminal (nicht Administrator) einfügen und Enter drücken. Kopieren
lässt sich der Kasten mit dem Symbol an seiner rechten oberen Ecke. Die Befehle laden die
passende Datei für den Rechner (x64 oder ARM64) aus dem neuesten Release, legen sie als
`caffeinate.exe` unter `%LOCALAPPDATA%\Programs\caffeinate` ab und tragen diesen Ordner in den `Path`
des eigenen Kontos ein. Administratorrechte braucht das nicht.

```powershell
$dir  = "$env:LOCALAPPDATA\Programs\caffeinate"
$arch = if ([Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') { 'aarch64' } else { 'x86_64' }
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WebRequest "https://github.com/azikal1973/caffeinate/releases/latest/download/caffeinate-$arch-windows.exe" -OutFile "$dir\caffeinate.exe" -UseBasicParsing
$key  = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Environment')
$path = $key.GetValue('Path', '', 'DoNotExpandEnvironmentNames')
$have = $path -split ';' | ForEach-Object { [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') }
if ($have -notcontains $dir) {
    $key.SetValue('Path', ((@($path -split ';') -ne '') + $dir) -join ';', 'ExpandString')
}
$key.Close()
# meldet Windows, dass sich die Umgebung geändert hat
[Environment]::SetEnvironmentVariable('CAFFEINATE_SETUP', '1', 'User')
[Environment]::SetEnvironmentVariable('CAFFEINATE_SETUP', $null, 'User')
```

Der `Path` wird dabei direkt in der Registry ergänzt, damit Einträge wie `%USERPROFILE%\…` erhalten
bleiben.

Danach **alle Terminal-Fenster schließen** und ein neues öffnen, denn nur neue Fenster sehen den
geänderten `Path`. Zur Probe:

```powershell
caffeinate -h
```

Erscheint `usage: caffeinate [-dirsu] [-t timeout] [-w Process ID] [command arguments...]`, ist
caffeinate installiert. Für ein Update führt man denselben Block noch einmal aus, während kein
caffeinate läuft.

<details>
<summary>Dasselbe von Hand, ohne PowerShell-Befehle</summary>

1. Unter Einstellungen › System › Info steht bei **Systemtyp** „x64-basierter Prozessor“ (Intel,
   AMD) oder „ARM-basierter Prozessor“ (etwa Snapdragon). Entsprechend
   `caffeinate-x86_64-windows.exe` oder `caffeinate-aarch64-windows.exe` von der
   [Release-Seite](https://github.com/azikal1973/caffeinate/releases/latest) unter „Assets“
   herunterladen.
2. Im Explorer in die Adressleiste `%LOCALAPPDATA%` eingeben, Enter. Dort in den Ordner `Programs`
   wechseln (fehlt er, ihn anlegen) und darin einen Ordner `caffeinate` anlegen.
3. Die heruntergeladene Datei in diesen Ordner verschieben und in `caffeinate.exe` umbenennen. Zeigt
   der Explorer keine Dateiendungen an, heißt sie dort `caffeinate-x86_64-windows` und wird nur in
   `caffeinate` umbenannt, sonst entsteht `caffeinate.exe.exe`. (Im Explorer schaltet Anzeigen ›
   Einblenden › Dateinamenerweiterungen die Endungen ein.)
4. Start-Knopf anklicken, `Umgebungsvariablen` tippen und „Umgebungsvariablen für dieses Konto
   bearbeiten“ öffnen. Oben unter „Benutzervariablen“ die Zeile **Path** auswählen, „Bearbeiten“,
   „Neu“, den Ordner eintragen (`%LOCALAPPDATA%\Programs\caffeinate`), zweimal „OK“.
5. Alle Terminal-Fenster schließen, ein neues öffnen und `caffeinate -h` eingeben, wie oben.

</details>

**Warnungen beim Herunterladen:** caffeinate ist nicht digital signiert. Edge meldet deshalb
eventuell, die Datei werde „nicht häufig heruntergeladen“. Dann über „…“ an der Meldung
„Beibehalten“ wählen und im folgenden Fenster „Mehr anzeigen“ › „Trotzdem beibehalten“. Ob die
Datei unverändert ist, zeigt der Vergleich mit den Prüfsummen des Releases. Erscheint dabei eine
Zeile, die auf `caffeinate-x86_64-windows.exe` (bzw. `aarch64`) endet, stimmt die Datei. Bleibt die
Ausgabe leer, stimmt sie nicht:

```powershell
Invoke-WebRequest https://github.com/azikal1973/caffeinate/releases/latest/download/SHA256SUMS -OutFile "$env:TEMP\SHA256SUMS" -UseBasicParsing
Select-String (Get-FileHash "$env:LOCALAPPDATA\Programs\caffeinate\caffeinate.exe").Hash "$env:TEMP\SHA256SUMS"
```

Ist unter Windows-Sicherheit › App- und Browsersteuerung › **Smart App Control** „Ein“ eingestellt,
kann Windows Programme ohne Signatur ganz blockieren, auch caffeinate. Ausnahmen für einzelne
Programme kennt Smart App Control nicht. Wer es deswegen ausschaltet, sollte vorher den Hinweis auf
der Einstellungsseite lesen: Je nach Windows-Version lässt es sich danach nur wieder einschalten,
indem man den PC zurücksetzt. Steht es auf „Auswertung“, kann Windows es später von selbst
einschalten.

#### 3. Benutzen

```powershell
caffeinate                                 # der Rechner bleibt wach, bis Strg+C
caffeinate -di                             # Rechner und Bildschirm bleiben an
caffeinate -t 7200                         # zwei Stunden lang (Angabe in Sekunden)
caffeinate robocopy D:\Fotos E:\Fotos /E   # wach, bis die Kopie fertig ist
```

Solange caffeinate läuft, zeigt es nichts an und das Terminal nimmt keine Befehle an. Das Fenster
darf minimiert werden, aber nicht geschlossen: **Schließen oder Strg+C beendet caffeinate**, danach
gilt wieder alles wie vorher. Für andere Arbeit öffnet man ein zweites Terminal oder einen neuen Tab
(Strg+Umschalt+T).

Wach bleiben, bis ein schon laufendes Programm fertig ist: Dessen Nummer (PID) steht im Task-Manager
(Strg+Umschalt+Esc) unter **Details** in der Spalte „PID“, oder `Get-Process` zeigt sie in der Spalte
„Id“, etwa `Get-Process -Name robocopy`. Dann:

```powershell
caffeinate -w 4712                         # 4712 durch die angezeigte PID ersetzen
```

Soll der Rechner über Nacht arbeiten, ohne dass Windows Update ihn neu startet (die Frage von Windows
mit „Ja“ beantworten):

```powershell
caffeinate -r
```

Die eigentliche Arbeit (etwa ein Kopiervorgang) läuft in einem anderen Fenster. caffeinate bleibt
offen, bis man es am nächsten Morgen mit Strg+C beendet. Solange es läuft, zeigt Einstellungen ›
Windows Update „Einige Einstellungen werden von Ihrer Organisation verwaltet“; das verschwindet mit
dem Ende. Was `-r` genau tut, steht [unten](#windows-update-aufhalten--r).

Ist das eigene Konto kein Administrator, fragt Windows beim Terminal (Administrator) nach Name und
Passwort eines Administrators. Das Terminal läuft dann unter dessen Konto und kennt den eigenen
`Path` nicht. Den vollen Pfad zeigt vorher ein normales Terminal mit `(Get-Command caffeinate).Source`.
Im Terminal (Administrator) gehört er in Anführungszeichen hinter ein `&`, etwa:

```powershell
& "C:\Users\anna\AppData\Local\Programs\caffeinate\caffeinate.exe" -r
```

Startet das Terminal unter dem anderen Konto nicht, geht es auch so: Start-Knopf, `PowerShell`
tippen, bei „Windows PowerShell“ „Als Administrator ausführen“ wählen.

Ob die Standby-Sperre wirkt, zeigt `powercfg /requests` in einem Terminal (Administrator): Unter
`SYSTEM:` (mit `-d` unter `DISPLAY:`, mit `-di` unter beiden) steht caffeinate.exe mit einer Zeile wie
`caffeinate asserting forever`. Was `-r` tut, erscheint dort nicht.

#### 4. Wenn etwas nicht klappt

| Meldung oder Verhalten | Ursache und Abhilfe |
|---|---|
| `Die Benennung "caffeinate" wurde nicht als Name eines Cmdlet, … erkannt.` (in PowerShell 7: `Der Begriff „caffeinate“ wird nicht als Name eines Cmdlets, … erkannt.`) | Das Terminal war schon vor der Installation offen: alle Terminal-Fenster schließen, neu öffnen. Hilft das nicht, mit `Get-ChildItem $env:LOCALAPPDATA\Programs\caffeinate` nachsehen, ob dort genau `caffeinate.exe` liegt. |
| `caffeinate: Windows Update lässt sich nur mit Administratorrechten aufhalten (Terminal als Administrator starten)` | `-r` braucht Administratorrechte. Am Terminal fragt caffeinate danach; in Skripten, mit umgeleiteter Fehlerausgabe, in Git Bash und über SSH nicht. Dort ein Terminal (Administrator) nehmen, siehe Schritt 1. |
| `caffeinate: Windows Update wird nicht aufgehalten: keine Administratorrechte erteilt` | Die Frage von Windows wurde mit „Nein“ beantwortet. |
| `caffeinate: robocopx: Das System kann die angegebene Datei nicht finden` | Den Befehl hinter caffeinate gibt es nicht, meist ein Tippfehler. caffeinate sucht ihn wie PowerShell im `Path`, nicht im aktuellen Ordner. Ein Skript im aktuellen Ordner startet `caffeinate .\name.cmd`, ein PowerShell-Skript `caffeinate powershell -File .\skript.ps1`. |
| `Eine Anwendungssteuerungsrichtlinie hat diese Datei blockiert.` | Smart App Control blockiert caffeinate, siehe Schritt 2. |
| Der Rechner geht trotzdem in den Standby | Beim Zuklappen des Laptops hilft `-l`. Der Netzschalter und Start › Ein/Aus › Energie sparen wirken immer, siehe [Was caffeinate unter Windows nicht verhindert](#was-caffeinate-unter-windows-nicht-verhindert). |
| Zuklappen bewirkt nach dem Ende nichts mehr | caffeinate `-l` und sein Wächter wurden gewaltsam beendet. `caffeinate -t 1` stellt die alten Einstellungen wieder her. |
| Der Hinweis „von Ihrer Organisation verwaltet“ bleibt nach dem Ende stehen | caffeinate `-r` wurde gewaltsam beendet (Task-Manager, Absturz, Strom weg). Im Terminal (Administrator) `caffeinate -r -t 1` ausführen, das stellt die alten Einstellungen wieder her. |

`CAFFEINATE_DEBUG` zeigt jeden Schritt an: `$env:CAFFEINATE_DEBUG = 1` und danach caffeinate im
selben Fenster starten.

#### 5. Deinstallieren

1. Jedes laufende caffeinate beenden (Strg+C oder Fenster schließen). Steht unter Einstellungen ›
   Windows Update noch „von Ihrer Organisation verwaltet“, vorher im Terminal (Administrator)
   `caffeinate -r -t 1` ausführen.
2. In einem normalen Terminal Programm und `Path`-Eintrag entfernen. Läuft noch ein caffeinate,
   sagen die Befehle das und ändern nichts:

```powershell
$dir = "$env:LOCALAPPDATA\Programs\caffeinate"
if (Get-Process caffeinate -ErrorAction SilentlyContinue) { 'caffeinate läuft noch, erst beenden' } else {
    Remove-Item -Recurse -Force $dir
    $key  = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Environment')
    $path = $key.GetValue('Path', '', 'DoNotExpandEnvironmentNames')
    $keep = @($path -split ';' | Where-Object { $_ -and [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') -ne $dir })
    $key.SetValue('Path', $keep -join ';', 'ExpandString')
    $key.Close()
    [Environment]::SetEnvironmentVariable('CAFFEINATE_SETUP', '1', 'User')
    [Environment]::SetEnvironmentVariable('CAFFEINATE_SETUP', $null, 'User')
}
```

Nach einem normalen Ende hinterlässt caffeinate nichts, auch nicht mit `-r` oder `-l`: Die Sicherungen
unter `HKLM\SOFTWARE\caffeinate` und `HKCU\SOFTWARE\caffeinate` werden dann gelöscht.

### Installieren und selbst bauen

Das fertige `caffeinate-x86_64-windows.exe` bzw. `caffeinate-aarch64-windows.exe` aus den Releases
als `caffeinate.exe` in ein Verzeichnis im `PATH` legen. Es braucht keine DLLs außer denen von
Windows.

Selbst bauen, auf Windows, Linux oder macOS, mit [zig](https://ziglang.org) (getestet mit
0.15.2) und GNU make:

```sh
make windows          # caffeinate-x86_64-windows.exe und caffeinate-aarch64-windows.exe
make test-windows     # in Git Bash; als Administrator auch Power Requests und -r
```

Ohne make: `zig cc -target x86_64-windows-gnu -O2 -s -o caffeinate.exe caffeinate_win.c -luser32 -ladvapi32 -lpowrprof -lshell32 -lole32`.
Jeder andere mingw-w64-gcc oder -clang geht ebenso.

### Umsetzung

| Flag | macOS-Assertion | Windows |
|---|---|---|
| `-i` | PreventUserIdleSystemSleep (Standard) | Power Request `SystemRequired` |
| `-d` | PreventUserIdleDisplaySleep | Power Requests `DisplayRequired` (der Bildschirm bleibt an) und `SystemRequired` |
| `-s` | PreventSystemSleep (nur am Netzteil) | `SystemRequired`, nur am Netz (alle 5 s geprüft) |
| `-u` | UserIsActive (Standard-Timeout 5 s) | eine Mausbewegung um 0 Pixel (setzt die Leerlaufzeit zurück, weckt den Bildschirm), dann wie `-d` |
| `-m` | PreventDiskIdle | kein Gegenstück, ohne Wirkung |
| `-l` | – | `SystemRequired`, dazu im Energieschema Zuklappen „Nichts unternehmen“ und Standby „Nie“, siehe unten |
| `-r` | – | Windows Update pausieren und Nutzungszeit mitführen, siehe unten |

Die Power Requests zeigt `powercfg /requests` (als Administrator) mit dem Grund, etwa
`caffeinate asserting forever`. Sie hängen am Prozess und fallen weg, wenn caffeinate endet, auch
wenn es per Task-Manager beendet wird.

Ohne `-r` braucht caffeinate keine Administratorrechte. Mit `-r` fragt Windows danach, wenn das
Terminal keine hat. Ein zweites, verborgenes caffeinate hält dann Windows Update auf und sonst
nichts; **ein command läuft weiter mit den eigenen Rechten**. Es endet mit dem ersten, auch wenn
dieses gewaltsam beendet wird, und setzt gleich danach die alten Einstellungen zurück. Wer „Nein“
wählt, bekommt eine Fehlermeldung, ein command läuft trotzdem.

Mit command startet caffeinate den Befehl und wartet auf ihn, denn Windows kennt kein `exec`. Der
Befehl bekommt den Rest der Befehlszeile unverändert, caffeinate endet mit seinem Exit-Code. Strg+C
geht an den Befehl, caffeinate selbst ignoriert es. Hat der Befehl keine Konsole (`caffeinate
notepad`), beendet Strg+C caffeinate, und das Programm läuft ohne Sperre weiter. Endet caffeinate
selbst, durch Strg+C, das Schließen des Fensters oder das Ende der Sitzung, ist der Exit-Status der,
den Windows dafür vorsieht (`0xC000013A`), auch mit command.

Den Befehl sucht caffeinate wie PowerShell: ein Name ohne Verzeichnis nur entlang `PATH`, nicht
zuerst im aktuellen Verzeichnis, wie es cmd.exe täte. Ohne Endung probiert es die aus `PATHEXT`,
von denen aber nur `.exe`, `.com`, `.bat` und `.cmd`. Was dort nicht liegt, gilt als nicht gefunden
(Exit 127). Eine Batchdatei startet es mit genau der gefundenen Datei über `cmd.exe /d /s /c`; liegt
sie in einem Pfad mit `%`, verweigert caffeinate den Start, weil cmd den Pfad sonst verändern würde. cmd liest deren Argumente dabei ein zweites Mal: Wer
caffeinate aus cmd.exe aufruft und in Argumenten `&`, `|`, `<`, `>` oder `^` mit `^` schützt, muss sie
doppelt schützen oder in Anführungszeichen setzen. Aus PowerShell und Git Bash gilt dasselbe wie
beim direkten Aufruf der Batchdatei.

### Zuklappen unter Windows (`-l`)

Eine Sperre gegen das Zuklappen kennt Windows nicht, nur die Einstellungen des Energieschemas. `-l`
stellt darin, solange caffeinate läuft, zwei Dinge um, am Netz und im Akkubetrieb: Zuklappen auf
„Nichts unternehmen“ und den Standby nach Leerlauf auf „Nie“. Administratorrechte braucht es dafür nicht.

- Die alten Werte sichert caffeinate vorher unter `HKCU\SOFTWARE\caffeinate\LidLease` und schreibt sie
  am Ende zurück, auch beim Abmelden oder Herunterfahren.
- Wird caffeinate gewaltsam beendet, setzt ein Wächterprozess (ein zweites `caffeinate.exe`) die Werte
  sofort zurück. Ist auch er weg, tut es das nächste caffeinate, egal mit welcher Option.
- Einen Wert, den man während des Laufs selbst ändert, lässt caffeinate so und meldet das.
- Wechselt das Energieschema, zieht caffeinate innerhalb von 5 Sekunden nach und setzt das alte zurück.
- Laufen mehrere `caffeinate -l`, verwaltet nur eines die Einstellungen, ein anderes übernimmt.
- Ein zugeklapptes Notebook unter Last gehört nicht in die Tasche: Es wird heiß, und der Akku entlädt sich.
- Fällt der Strom aus, gelten die Akku-Werte, die `-l` ebenfalls umgestellt hat: Das Notebook läuft
  weiter. Die Aktion bei kritischem Akkustand ändert `-l` nicht, Windows sichert sich also selbst.
- Endet caffeinate bei geschlossenem Deckel, holt Windows den Standby beim Zuklappen nicht nach.
  Es gilt dann wieder die Leerlaufzeit.

Eine Garantie ist das nicht: Auf Notebooks mit Modern Standby gibt es Berichte, dass sie trotz „Nichts
unternehmen“ schlafen gingen. Vor dem ersten Einsatz also einmal ausprobieren.

### Windows Update aufhalten (`-r`)

Für Windows Update gibt es keine Sperre, die an einem Prozess hängt. `-r` setzt deshalb zwei
Einstellungen und behandelt sie wie eine Sperre mit Ablaufzeit:

- **Pause:** dieselbe Pause wie unter Einstellungen › Windows Update, jeweils bis 24 Stunden im
  Voraus und alle 30 Minuten verlängert. Es wird kein neues Update installiert, also verlangt auch
  keines einen Neustart. Hat man selbst länger pausiert, bleibt die eigene Pause stehen.
- **Nutzungszeit:** Ein Update, das schon vor dem Start installiert war, startet den Rechner
  außerhalb der Nutzungszeit neu. Die Richtlinie dafür (`SetActiveHours`, `ActiveHoursStart`,
  `ActiveHoursEnd`) legt caffeinate von einer Stunde vor jetzt bis 17 Stunden danach. Mehr als
  18 Stunden erlaubt Windows nicht. Weil caffeinate das Fenster mitschiebt, ist es nie außerhalb der
  Nutzungszeit. Solange `-r` läuft, zeigt die Seite Windows Update „Einige Einstellungen werden von
  Ihrer Organisation verwaltet“.

Bevor caffeinate einen Wert zum ersten Mal ändert, sichert es den alten unter
`HKLM\SOFTWARE\caffeinate`. Am Ende schreibt es die alten Werte zurück, auch beim Abmelden,
Herunterfahren oder Neustart, und zwar je Gruppe (Nutzungszeit, Pause): Hat jemand anderes einen
Wert der Gruppe inzwischen geändert, bleibt die ganze Gruppe so, wie sie ist. Eine solche Änderung
während des Laufs, etwa „Updates fortsetzen“ in den Einstellungen, bemerkt caffeinate bei der nächsten
Verlängerung; es meldet sie und lässt die Gruppe ab dann in Ruhe. Nach dem Aufwachen aus dem Standby
und nach einer Zeitumstellung verlängert caffeinate sofort.

Wird caffeinate gewaltsam beendet, läuft die Pause nach spätestens 24 Stunden aus. Die Richtlinie
zur Nutzungszeit bleibt dagegen stehen, samt Hinweis auf die Verwaltung durch die Organisation, bis
zum nächsten `caffeinate -r`: Das stellt die alten Werte wieder her, ein kurzes `caffeinate -r -t 1`
räumt also auf.

Laufen mehrere `caffeinate -r`, verwaltet nur eines die Einstellungen, die anderen sagen, dass sie
warten. Endet es, auch gewaltsam, übernimmt ein anderes.

Grenzen:

- Microsoft dokumentiert die Richtlinie zur Nutzungszeit, aber keine Schnittstelle für die Pause.
  caffeinate schreibt dieselben Werte wie die Einstellungen-App. Ein Windows-Update könnte das
  ändern.
- Auf verwalteten Rechnern (Intune, Gruppenrichtlinie mit Fristen für Updates und Neustarts) setzt
  sich die Frist durch.
- Nach dem Ende holt Windows Update alles nach und startet außerhalb der Nutzungszeit neu.

### Was caffeinate unter Windows nicht verhindert

- Standby, den man selbst auslöst: Start › Ein/Aus › Energie sparen oder den Netzschalter, ohne `-l`
  auch das Zuklappen des Laptops. Das gilt ebenso für `-i` auf Linux und dem Mac. Gegen den Netzschalter
  hilft nur die Einstellung unter Systemsteuerung › Hardware und Sound › Energieoptionen ›
  „Auswählen, was beim Drücken von Netzschaltern geschehen soll“.
- Abmelden: Das tut Windows nicht von selbst. Ein gesperrter Bildschirm hält keine Programme an,
  Terminals laufen dahinter weiter. Mit `-d` bleibt der Bildschirm an, eine Sperre, die beim
  Ausschalten des Bildschirms kommt, bleibt damit aus. Ob ein Bildschirmschoner mit Anmeldung oder
  die Richtlinie „Computer: Inaktivitätsgrenze“ trotzdem sperrt, ist nicht geprüft.
- Neustarts, die ein Administrator oder ein Installer auslöst.

### Ohne caffeinate: Bordmittel

Diese Einstellungen hängen an keinem Prozess und gelten, bis man sie zurücknimmt:

```powershell
powercfg /change standby-timeout-ac 0    # am Netz nie Standby; zurück z. B. mit 30 (Minuten)
powercfg /change monitor-timeout-ac 0    # Bildschirm bleibt an
powercfg /requests                       # wer gerade Standby oder Bildschirm-Aus verhindert (Administrator)
```

Dieselben Zeiten stellt man unter Einstellungen › System › Strom und Akku › Bildschirm und
Ruhezustand ein; die Seite findet auch die Suche in den Einstellungen nach „Energiesparmodus“.

Updates pausieren (bis zu fünf Wochen) und die Nutzungszeit (bis zu 18 Stunden) stellt man unter
Einstellungen › Windows Update ein. Microsofts PowerToys enthalten mit „Awake“ ein Werkzeug, das
den Rechner wach hält. Neustarts durch Updates hält es nicht auf.

### Tests unter Windows

`tests/windows.sh` läuft in Git Bash. Es prüft Optionen, Meldungen, Exit-Codes, den Start von
Befehlen (Anführungszeichen, `.cmd` über PATHEXT), `-t`, `-w` und `-l`. Für `-l` ändert es kurz das
Energieschema (Zurücksetzen nach Ende und nach `taskkill /F`, Übergabe, Schemawechsel, Änderung durch
den Nutzer) und stellt es danach wieder her. Als Administrator prüft es
außerdem die Power Requests in `powercfg /requests` und `-r` in der Registry. Dazu gehören das
Zurücksetzen nach Ende und nach `taskkill /F`, die Übergabe zwischen zwei `caffeinate -r` (auch
wenn das erste gewaltsam endet), eine längere eigene Pause und eine während des Laufs geänderte
Nutzungszeit. Bricht der Test ab, setzt er seine eigenen Änderungen zurück. Die CI baut die Binaries mit zig unter Linux und testet sie auf Windows x64 und
ARM64 mit Administratorrechten.

## Tests

`make test` startet drei Skripte:

- `tests/smoke.sh` prüft Optionen, Meldungen und Exit-Codes. Es braucht keinen D-Bus und legt auch
  auf einem Desktop keine echten Sperren an.
- `tests/dbus.sh` startet einen privaten dbus-daemon mit Mock-Diensten und prüft, welche Sperre wo
  angelegt und wieder freigegeben wird: KDE, XFCE, GNOME, logind, ConsoleKit2, Neustart eines Dienstes,
  Ende des Session-Busses, ignorierte Signale, Netzteil-Erkennung, die Deckel-Sperre (`-l`) und die
  Anleitung beim Start ohne Argumente. Es braucht `dbus-daemon` und python3 mit PyGObject, für
  die Netzteil-Tests außerdem `unshare`. Was fehlt, wird übersprungen. Der echte Session- und System-Bus
  bleiben unberührt.
- `tests/x11.sh` startet Xvfb mit Cookie-Anmeldung und prüft, dass `-d` den Bildschirmschoner des
  X-Servers aussetzt und `-u` ihn beendet. Es braucht `Xvfb` und python3.

Die CI (`.github/workflows/build.yml`) baut und testet auf Arch, Debian stable/oldstable, Ubuntu
22.04, Fedora (clang), Rocky Linux 8, openSUSE Tumbleweed und Alpine (musl). Zusätzlich baut sie das
statische Binary für x86_64 und aarch64, lässt alle Tests damit laufen und startet es auf weiteren
Distributionen. Bei einem Tag `v*` hängt sie die Binaries an das Release.

Von Hand geprüft wurden außerdem NixOS 26.05 (Flake-Build, alle Tests, echtes logind ohne polkit)
und Void Linux mit glibc und musl (alle Tests, echtes elogind mit polkit), jeweils im Container.

Zur Fehlersuche: `CAFFEINATE_DEBUG=1 caffeinate …`

## Aufbau des Codes

Der Quelltext ist auf Englisch kommentiert. Am Anfang von `caffeinate.c` steht, was das Programm tut
und nach welchen Mustern es gebaut ist:

- Eine Sperre hängt immer an einer offenen Verbindung (Session-Bus, logind-fd, X-Server) und fällt
  mit ihr weg. Es kann deshalb keine Sperre zurückbleiben, auch nicht nach `kill -9`.
- Die Desktop-Dienste stehen als Tabellen mit Rangfolge im Code. Der erste laufende Dienst bekommt
  die Sperre, logind ist der Ersatz dahinter.
- Ein Thread, eine `poll()`-Schleife: Signale, Prozessende, Bus und X-Server kommen als
  Dateideskriptoren an, alle Fristen sind absolute Zeitpunkte.
- Ereignisse markieren eine Sperre nur als veraltet. Ein eigener Schritt gleicht danach ab, was
  gewünscht ist und was tatsächlich gehalten wird.

Darauf folgen die Abschnitte Assertions, Helpers, D-Bus, X11, Power supply, Acquire and release und
main, jeweils mit eigener Einleitung. Die Meldungen des Programms bleiben deutsch.

`caffeinate_win.c` ist die Windows-Fassung mit demselben Aufbau. Eine Sperre ist ein Power Request,
der an einem Handle hängt. Gewartet wird in einer einzigen `MsgWaitForMultipleObjects`-Schleife.
`-r` und `-l` sind mit Sicherung und einem benannten Mutex als Sperren nachgebaut. `caffeinate.h`
enthält, was beide teilen: die Assertion-Typen, die Usage-Zeile, die Anleitung und das Einlesen der
Optionen.

## Lizenz

MIT, siehe [LICENSE](LICENSE). Der Code ist eine eigene Implementierung. Apples caffeinate.c
(APSL 2.0) diente als Verhaltensreferenz, daraus wurde kein Code übernommen.
