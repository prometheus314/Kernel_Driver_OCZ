# OpenRevo

Linux-Kernelmodul, das die vier SSDs einer OCZ-RevoDrive-PCIe-Karte zu
**einem** Laufwerk `/dev/revo0` zusammenfasst (Striping, wie RAID 0). Die
Hardware bedient weiterhin der unveränderte Kernel-Treiber `mvsas`; OpenRevo
sitzt darüber.

**Stand: Version 0.6.0, Entwicklungsversion.** Auf einer RevoDrive 3 X2
installiert und getestet (Lesen, Schreiben, Dateisystem, Neustart), aber
nicht langzeiterprobt. Was getestet ist und was nicht, steht in
[docs/TESTS.md](docs/TESTS.md).

> **Drei Dinge vorab**
>
> 1. **Keine Redundanz.** Fällt eine der vier SSDs aus, sind alle Daten des
>    Laufwerks verloren. Nichts ablegen, was es nicht woanders noch gibt.
> 2. **Kein Ruhezustand (Suspend/Hibernate).** Nach dem Aufwachen friert der
>    Rechner beim ersten Zugriff auf die Karte ein. Ruhezustand abschalten,
>    siehe [Abschnitt 7](#7-kein-ruhezustand-suspend).
> 3. **Die einzelnen SSDs (`sda`…`sdd`) nie direkt benutzen**, solange ein
>    OpenRevo-Laufwerk darauf liegt: kein `mkfs`, `mdadm`, `wipefs`, `dd`
>    oder Partitionieren auf den Mitgliedern.

## Inhalt

1. [Voraussetzungen](#1-voraussetzungen)
2. [Vor dem ersten Einsatz: was liegt auf der Karte?](#2-vor-dem-ersten-einsatz-was-liegt-auf-der-karte)
3. [Kompilieren und probeweise laden](#3-kompilieren-und-probeweise-laden)
4. [Fest installieren (DKMS)](#4-fest-installieren-dkms)
5. [Laufwerk anlegen](#5-laufwerk-anlegen)
6. [Bei jedem Neustart automatisch einbinden](#6-bei-jedem-neustart-automatisch-einbinden)
7. [Kein Ruhezustand (Suspend)](#7-kein-ruhezustand-suspend)
8. [Sicher verwenden](#8-sicher-verwenden)
9. [Befehle im Überblick](#9-befehle-im-überblick)
10. [Fehlersuche](#10-fehlersuche)
11. [Daten ohne das Modul lesen](#11-daten-ohne-das-modul-lesen)
12. [Entfernen](#12-entfernen)
13. [Messwerte, Tests, Aufbau des Repositorys](#13-messwerte-tests-aufbau-des-repositorys)

---

## 1. Voraussetzungen

| | |
|---|---|
| Karte | OCZ RevoDrive 3 X2 (PCI-ID `1b85:1041`, vier SSDs). Nur diese ID ist freigeschaltet. |
| Kernel | 6.12 oder neuer. Gebaut und getestet gegen 6.12, 6.18, 7.0, 7.3 und 7.4-rc4; auf der Karte gelaufen mit Ubuntu 7.0.0-44. |
| Treiber | `mvsas` muss die Karte bedienen (Standard). Nicht blacklisten, nicht entladen. |
| Pakete | `build-essential`, Kernel-Header, `dkms`, `python3` |

```bash
sudo apt install build-essential linux-headers-$(uname -r) dkms python3
```

Prüfen, ob die Karte erkannt wird (ohne root, liest nur):

```bash
python3 tools/revo-inventory
```

Die Ausgabe muss vier Mitglieder zeigen und mit
`=> topology complete and unambiguous` enden. Die Gerätenamen (`sda`…`sdd`)
können auf jedem Rechner und nach jedem Neustart anders sein; OpenRevo
richtet sich nach dem Anschluss (PHY) auf der Karte, nicht nach dem Namen.

> Liegt der Quellbaum auf einer Freigabe ohne Ausführungsrechte (CIFS/SMB),
> Skripte mit `sh …` bzw. `python3 …` aufrufen, wie in dieser Anleitung.

## 2. Vor dem ersten Einsatz: was liegt auf der Karte?

Beim Anlegen des Laufwerks geht verloren, was vorher als Array auf den SSDs
lag. Deshalb zuerst nachsehen:

```bash
sudo python3 tools/revo-inventory --signatures
```

Für jedes Mitglied steht dort eine Zeile `wipefs: …`.

- `wipefs: (none)` – die SSDs sind leer, weiter mit Abschnitt 3.
- `linux_raid_member` oder etwas anderes – es liegt ein altes Array oder
  Dateisystem darauf. **Erst klären, ob die Daten noch gebraucht werden.**
  OpenRevo schreibt seine Metadaten bei 4 KiB, genau dorthin, wo auch ein
  mdadm-Superblock liegt; `revoctl init` verweigert in diesem Fall die
  Arbeit, bis man es ausdrücklich erlaubt (`--overwrite-foreign`).

Ein altes mdadm-Array bewusst entfernen (Namen vorher mit `revo-inventory`
prüfen – das sind die SSDs der Karte, nicht die Systemplatte):

```bash
mkdir -p ~/revo-md-backup
for d in sda sdb sdc sdd; do
  sudo dd if=/dev/$d of=$HOME/revo-md-backup/$d-first-MiB.img bs=1M count=1
  sudo mdadm --zero-superblock /dev/$d
done
```

## 3. Kompilieren und probeweise laden

Dieser Abschnitt ist zum Ausprobieren. Für den Dauerbetrieb gleich
[Abschnitt 4](#4-fest-installieren-dkms) nehmen; dort wird ebenfalls
kompiliert.

```bash
make -C driver                        # gegen den laufenden Kernel
make -C driver KDIR=/pfad/zum/kernel  # gegen einen anderen Kernel
```

Ergebnis ist `driver/openrevo.ko`. Wichtig:

- Immer über `make -C driver` bauen. Das Makefile führt zuerst kleine
  Probe-Übersetzungen aus (`driver/compat/`), mit denen sich der Treiber an
  die Kernel-Version anpasst. Ein direkter kbuild-Aufruf
  (`make -C /lib/modules/…/build M=…`) lässt das aus und schlägt fehl.
- Auf einer Freigabe ohne Ausführungsrechte vorher lokal kopieren:

  ```bash
  cp -r driver /tmp/openrevo-build && make -C /tmp/openrevo-build
  ```

- Die Meldungen „the compiler differs …“ und „Skipping BTF generation“ sind
  harmlos.

Probeweise laden und wieder entladen:

```bash
sudo insmod /tmp/openrevo-build/openrevo.ko   # tut noch nichts
sudo python3 tools/revoctl scan               # beansprucht die vier SSDs, schreibt nichts
python3 tools/revoctl status
sudo python3 tools/revoctl release revo0      # SSDs wieder freigeben
sudo rmmod openrevo
```

Das Laden allein verändert nichts. Erst `scan` beansprucht die SSDs
exklusiv und liest je zwei Metadatenblöcke. Geschrieben wird erst bei
`init` (Abschnitt 5) und später durch normale Benutzung des Laufwerks.

## 4. Fest installieren (DKMS)

```bash
sudo sh packaging/install.sh
```

Das Skript

- kopiert den Treiber nach `/usr/src/openrevo-<Version>` und baut und
  installiert ihn mit **DKMS**. DKMS baut das Modul bei jedem
  Kernel-Update automatisch neu;
- legt `revoctl`, `revo-inventory` und `revo-verify-read` nach
  `/usr/local/sbin` (danach ohne `python3 tools/…` aufrufbar);
- installiert die systemd-Unit `openrevo.service` (noch ausgeschaltet);
- installiert die udev-Regel `60-openrevo-storage.rules`. Sie ist nötig,
  damit `/dev/disk/by-uuid/…` für das Laufwerk entsteht – ohne sie
  funktioniert der fstab-Eintrag aus Abschnitt 6 nicht.

Es lädt das Modul nicht, schaltet nichts ein und fasst keine SSD an.
Kontrolle:

```bash
modinfo openrevo | head -3
dkms status | grep openrevo
```

Nach einer Änderung am Quelltext einfach `sudo sh packaging/install.sh`
erneut ausführen.

**Secure Boot:** DKMS signiert das Modul mit dem lokalen MOK-Schlüssel. Ist
Secure Boot eingeschaltet, muss dieser Schlüssel in der Firmware eingetragen
sein (`mokutil --import`), sonst lädt der Kernel das Modul nicht. Mit
ausgeschaltetem Secure Boot genügt die Installation; die Kernel-Meldung
„module verification failed“ ist dann folgenlos. (Mit Secure Boot nicht
getestet.)

## 5. Laufwerk anlegen

Einmalig. Voraussetzung: Abschnitt 2 erledigt, Modul installiert.

```bash
sudo modprobe openrevo
sudo revoctl scan
```

Erwartete Ausgabe bei leeren SSDs:

```
revo0  VALIDATED  [pci-0000:06:00.0]
  reason: no OpenRevo layout, explicit initialisation required
  member 0: sda    port 0  111.8 GiB  metadata none/none
  …
```

Jetzt initialisieren. Das ist der erste Schritt, der auf die SSDs schreibt
(je zwei 4-KiB-Blöcke bei 4 KiB und 512 KiB):

```bash
sudo revoctl init revo0 --backup-dir ~/revo-backup --chunk-kib 512
```

- `--backup-dir` ist Pflicht: Vorher wird das erste MiB jeder SSD dorthin
  gesichert. Ein Verzeichnis nehmen, das **nicht** auf der Karte liegt.
- `--chunk-kib 512` ist für die RevoDrive 3 X2 empfohlen (965 MiB/s
  sequenziell statt 526 MiB/s mit dem Standardwert 128). Die Chunk-Größe
  lässt sich später nur durch Auflösen und Neuanlegen ändern.
- Zur Bestätigung muss die angezeigte Topologie-ID (z. B.
  `pci-0000:06:00.0`) eingetippt werden.

Danach existiert `/dev/revo0`, zunächst **schreibgeschützt**:

```bash
revoctl status          # revo0  READ_ONLY …  metadata ok/ok
sudo revoctl rw revo0   # Schreiben erlauben → ACTIVE
```

Dateisystem anlegen und einhängen:

```bash
sudo mkfs.ext4 -L revo /dev/revo0
sudo mkdir -p /mnt/revo
sudo mount /dev/revo0 /mnt/revo
sudo chown $USER: /mnt/revo        # damit der eigene Benutzer schreiben darf
```

### Zustände

| Zustand | Bedeutung | `/dev/revoN` |
|---|---|---|
| `VALIDATED` | Karte vollständig, SSDs beansprucht, noch kein OpenRevo-Laufwerk | – |
| `LOCKED` | etwas stimmt nicht (SSD fehlt, Metadaten widersprüchlich); Grund in `reason` | – |
| `READ_ONLY` | Laufwerk vorhanden, jeder Schreibzugriff wird abgelehnt | ja |
| `ACTIVE` | Laufwerk vorhanden, Schreiben erlaubt | ja |
| `FAILED` | eine SSD ist weggefallen; das Laufwerk wird entfernt | wird entfernt |

In `VALIDATED` und `LOCKED` bleiben die SSDs absichtlich beansprucht, damit
niemand einen Teil des Satzes einzeln benutzt.

## 6. Bei jedem Neustart automatisch einbinden

Ohne die folgenden Schritte lädt sich nach einem Neustart nichts von
selbst – das ist Absicht. Drei Dinge einschalten:

**a) Laufwerk für den Autostart eintragen**

```bash
sudo revoctl autostart revo0 rw
```

Das schreibt die **UUID des Arrays** (nicht den Namen `revo0`) nach
`/etc/openrevo/arrays.conf`. `rw` heißt: beim Start auf Schreiben schalten;
`ro` ließe es schreibgeschützt, `off` entfernt den Eintrag.

**b) Unit einschalten**

```bash
sudo systemctl enable --now openrevo.service
systemctl status openrevo.service --no-pager | head -8
```

Erwartet: `active (exited)` und die Zeile `revo0: ACTIVE (array …)`.

**c) Dateisystem in `/etc/fstab` eintragen**

Die UUID des Dateisystems ermitteln und eine Zeile anhängen:

```bash
sudo blkid -s UUID -o value /dev/revo0
```

```
UUID=<diese-uuid>  /mnt/revo  ext4  nofail,x-systemd.requires=openrevo.service  0  2
```

Beide Optionen sind wichtig:

- `x-systemd.requires=openrevo.service` – erst das Laufwerk hochbringen,
  dann einhängen; beim Herunterfahren erst aushängen, dann freigeben.
- `nofail` – fehlt die Karte oder ist das Laufwerk gesperrt, startet der
  Rechner trotzdem normal; nur `/mnt/revo` bleibt leer. Ohne `nofail` bliebe
  der Rechner in diesem Fall beim Booten im Notfallmodus hängen.

Dann testen, ohne neu zu starten:

```bash
sudo systemctl daemon-reload
sudo umount /mnt/revo && sudo mount /mnt/revo && findmnt /mnt/revo
```

**Nach einem Neustart prüfen:**

```bash
systemctl status openrevo.service --no-pager | head -8
revoctl status
findmnt /mnt/revo
```

### Was beim Booten passiert

1. `openrevo.service` lädt das Modul und sucht die Karte. Die SSDs
   erscheinen erst einige Sekunden nach `mvsas`; die Unit wartet bis zu
   60 Sekunden auf die eingetragenen Arrays.
2. Eingetragene Arrays mit `rw` werden auf Schreiben geschaltet.
3. systemd prüft das Dateisystem (`fsck`) und hängt es ein.

Die Unit **initialisiert und repariert nie**. Fehlt ein Array oder ist es
gesperrt, schlägt sie fehl und nennt den Grund:

```bash
journalctl -b -u openrevo.service --no-pager
revoctl status
```

### Nach einem Kernel-Update

DKMS baut das Modul für den neuen Kernel automatisch. Nach dem Neustart in
den neuen Kernel dieselben drei Prüfbefehle wie oben, zusätzlich
`dkms status | grep openrevo`. Steht dort der neue Kernel nicht, hilft
`sudo dkms autoinstall` oder ein erneutes `sudo sh packaging/install.sh`.
(Ein Kernel-Update ist mit dieser Installation noch nicht erprobt.)

## 7. Kein Ruhezustand (Suspend)

**Den Rechner mit dieser Karte nicht in den Ruhezustand schicken.**

Der Kernel-Treiber `mvsas` hat keine Unterstützung für Suspend/Resume. Im
Test (30 Sekunden Suspend-to-RAM) sah nach dem Aufwachen alles normal aus;
der erste Lesezugriff auf eine der SSDs hat den Rechner dann vollständig
eingefroren. Nur ein harter Neustart half. Wäre das Laufwerk dabei
eingehängt gewesen, wären ungeschriebene Daten verloren gegangen.

Das liegt an der Karte und `mvsas`, nicht an OpenRevo, und gilt genauso für
mdadm oder direkten Zugriff auf die SSDs. Hibernate ist nicht getestet und
aus demselben Grund als unsicher anzusehen.

Ruhezustand systemweit abschalten:

```bash
sudo systemctl mask sleep.target suspend.target hibernate.target \
  hybrid-sleep.target suspend-then-hibernate.target
```

Danach kann weder das Menü noch eine Energiespar-Automatik den Rechner
schlafen legen. Kontrolle: `systemctl is-enabled suspend.target` meldet
`masked`. Rückgängig mit `unmask` statt `mask` – aber nur, wenn die Karte
ausgebaut ist. Bildschirm abschalten und Herunterfahren sind unbedenklich.

## 8. Sicher verwenden

### Daten

- **Sicherung.** Das Laufwerk ist ein Stripe-Set ohne Redundanz. Ein
  Defekt einer einzigen SSD, ein Kartenausfall oder ein Fehler in diesem
  (jungen) Treiber kostet alle Daten. Geeignet für Daten, die sich
  wiederbeschaffen lassen oder regelmäßig gesichert werden.
- **SMART im Blick behalten.** Die SSDs sind einzeln sichtbar:
  `sudo smartctl -x /dev/sda` (ebenso die anderen). Zusammengefasste Werte
  für `revo0` gibt es nicht. Die RevoDrive-SSDs sind alt; steigende
  Fehlerzähler ernst nehmen.
- **Kein TRIM.** Das Laufwerk meldet kein DISCARD; `fstrim` und die
  Mount-Option `discard` bewirken nichts.

### Die Mitglieder in Ruhe lassen

- Auf `sda`…`sdd` nie direkt schreiben, partitionieren oder ein anderes
  RAID anlegen. Der Kernel schützt die SSDs vor dem Einhängen und vor
  anderen exklusiven Nutzern, **nicht** aber vor einem `dd` oder `wipefs`
  von root.
- Die Namen `sdX` sind nicht stabil. Vor jedem Befehl, der eine einzelne
  SSD anspricht, mit `revo-inventory` nachsehen, welche Geräte zur Karte
  gehören.
- Das Laufwerk über `/dev/revo0`, `/dev/disk/by-uuid/…` oder
  `/dev/disk/by-id/openrevo-<Array-UUID>` ansprechen.
- `mvsas` nicht blacklisten und nicht entladen, die Karte nicht per sysfs
  abmelden (`unbind`, `remove`), solange das Laufwerk benutzt wird.

### Im Betrieb

- **Herunterfahren und Neustarten** sind unkritisch: systemd hängt aus,
  gibt das Laufwerk frei und beendet dann.
- **Stromausfall oder Absturz:** Das Dateisystem-Journal fängt das ab wie
  bei jeder Platte; beim nächsten Start läuft `fsck`. Die SSDs haben einen
  flüchtigen Schreibcache – was nicht mit `sync` oder vom Journal bestätigt
  wurde, kann fehlen. (Stromausfall ist nicht eigens getestet.)
- **Von Hand abbauen** immer in dieser Reihenfolge:

  ```bash
  sudo umount /mnt/revo
  sudo systemctl stop openrevo.service     # oder: revoctl ro revo0 && revoctl release revo0
  ```

  Solange etwas eingehängt oder geöffnet ist, verweigert der Treiber das
  Umschalten und die Freigabe („device is in use“).
- **`iostat` zeigt für `revo0` Nullen.** Der Treiber führt aus
  Geschwindigkeitsgründen keine eigene Statistik; die Zahlen stehen bei
  `sda`…`sdd`.
- **Nicht von `revo0` booten.** Es gibt keine initramfs-Integration; das
  Laufwerk ist als Datenplatte gedacht.

### Wenn eine SSD ausfällt oder die Karte verschwindet

Der Treiber markiert das Laufwerk sofort als ausgefallen: Alle weiteren
Zugriffe scheitern mit Fehler (kein Hänger, kein stilles Weiterschreiben),
`/dev/revo0` verschwindet, die übrigen SSDs werden freigegeben. Es gibt
keinen Notbetrieb und keinen Rebuild.

- Dateisystem aushängen (`sudo umount -l /mnt/revo`, falls nötig).
- `revoctl status` und `sudo dmesg | grep -iE 'openrevo|mvsas|sd[a-d]'`
  ansehen.
- War es ein vorübergehendes Problem (Kontakt, Kabel, Neustart) und sind
  alle vier SSDs wieder da: `sudo revoctl scan` – das Laufwerk kommt
  schreibgeschützt zurück; `fsck` vor dem erneuten Einhängen.
- Ist eine SSD wirklich defekt, sind die Daten des Laufwerks verloren.

(Diese Abläufe sind in virtuellen Tests geprüft, auf der echten Karte noch
nicht.)

### Laufwerk auflösen oder neu anlegen

```bash
sudo umount /mnt/revo
sudo revoctl ro revo0
sudo revoctl destroy revo0      # verlangt die Array-UUID als Bestätigung
```

Danach sind die SSDs freigegeben und leer (der nächste `revoctl scan` zeigt
`VALIDATED`), alle Daten des Laufwerks sind unerreichbar. Den Autostart-Eintrag (`revoctl autostart … off` vorher, oder
die Zeile in `/etc/openrevo/arrays.conf`) und die fstab-Zeile anpassen,
sonst meldet die Unit beim nächsten Start ein fehlendes Array.

## 9. Befehle im Überblick

| Befehl | Wirkung | schreibt auf die SSDs? |
|---|---|---|
| `revo-inventory [--signatures]` | zeigt Karte und Mitglieder | nein |
| `revoctl status` | Zustand aller Karten (ohne root) | nein |
| `revoctl scan` | Karten suchen, SSDs beanspruchen | nein |
| `revoctl init CARD --backup-dir DIR [--chunk-kib N]` | Laufwerk anlegen | **ja**, Metadaten |
| `revoctl rw CARD` / `ro CARD` | Schreiben erlauben / verbieten | nein |
| `revoctl release CARD` | Laufwerk abbauen, SSDs freigeben | nein |
| `revoctl destroy CARD` | Metadaten löschen (Laufwerk auflösen) | **ja**, Metadaten |
| `revoctl autostart CARD rw\|ro\|off` | Eintrag für den Start beim Booten | nein |
| `revoctl up` / `down` | was `openrevo.service` aufruft | nein |
| `revo-verify-read CARD` | vergleicht `/dev/revoN` lesend mit den SSDs | nein |
| `revo-baseline` | Durchsatzmessung, nur lesend (Modul darf nicht geladen sein) | nein |

## 10. Fehlersuche

| Symptom | Ursache und Abhilfe |
|---|---|
| `revoctl: the openrevo module is not loaded` | `sudo modprobe openrevo` (bzw. `systemctl start openrevo.service`) |
| `No cards` nach dem Laden | noch nicht gesucht: `sudo revoctl scan`; zeigt `revo-inventory` vier Mitglieder? |
| Zustand `LOCKED` | `reason` lesen. Fehlt (noch) eine SSD: etwas warten, erneut `sudo revoctl scan`. Bei widersprüchlichen Metadaten nichts überschreiben, erst die Ursache klären. |
| `init` bricht ab: „foreign metadata“ | altes Array/Dateisystem auf den SSDs, siehe Abschnitt 2 |
| „device is in use“ bei `ro`, `release`, `destroy` | noch eingehängt oder geöffnet; `findmnt /mnt/revo`, `sudo lsof /mnt/revo` |
| Schreiben scheitert („Read-only file system“), Einhängen nur lesend möglich | Laufwerk ist `READ_ONLY`: `sudo revoctl rw revo0` |
| Nach dem Booten ist `/mnt/revo` leer | `systemctl status openrevo.service mnt-revo.mount`; gibt es `/dev/disk/by-uuid/<fs-uuid>`? Fehlt der Link, fehlt die udev-Regel → `sudo sh packaging/install.sh` |
| Booten hängt 90 s | fstab-Zeile ohne passende udev-Regel oder mit falscher UUID |
| `umount: target is busy` | ein Terminal steht noch in `/mnt/revo` (`cd ~`) |
| Rechner friert nach dem Aufwachen ein | Suspend, siehe Abschnitt 7 |
| Modul lädt nach Kernel-Update nicht | `dkms status`; `sudo dkms autoinstall` |

Meldungen des Treibers: `sudo dmesg | grep openrevo`.

## 11. Daten ohne das Modul lesen

Das Format ist offen dokumentiert ([docs/LAYOUT.md](docs/LAYOUT.md)) und
entspricht `dm-striped` mit 1 MiB Versatz. Die Daten sind daher auch ohne
OpenRevo lesbar – etwa von einem Rettungssystem aus. Bei vier Mitgliedern
und 512-KiB-Chunks (1024 Sektoren):

```bash
# <laenge> = Größe von /dev/revo0 in Sektoren (revoctl status / array_sectors)
sudo dmsetup create revo-rescue --readonly --table \
  "0 <laenge> striped 4 1024 /dev/<m0> 2048 /dev/<m1> 2048 /dev/<m2> 2048 /dev/<m3> 2048"
sudo mount -o ro /dev/mapper/revo-rescue /mnt/rescue
```

`<m0>…<m3>` in der Reihenfolge, die `revo-inventory` zeigt (Index 0 bis 3,
nach PHY sortiert). Bei 128-KiB-Chunks steht `256` statt `1024`.

Die Sicherungen, die `revoctl init` anlegt (`…-first-MiB.img`), stellen den
Zustand **vor** der Initialisierung wieder her:
`dd if=… of=/dev/<mitglied> bs=1M count=1 conv=fsync` – nur bei
freigegebenem Laufwerk und nur, wenn man genau das will.

## 12. Entfernen

```bash
sudo umount /mnt/revo
sudo systemctl disable --now openrevo.service
sudo sed -i '/x-systemd.requires=openrevo.service/d' /etc/fstab
sudo sh packaging/install.sh --uninstall
sudo rmmod openrevo
```

Die Daten auf den SSDs und `/etc/openrevo` bleiben erhalten. Die Maskierung
des Ruhezustands (Abschnitt 7) erst aufheben, wenn die Karte ausgebaut ist.

## 13. Messwerte, Tests, Aufbau des Repositorys

Gemessen auf der RevoDrive 3 X2 mit 512-KiB-Chunks (Details:
[docs/PHASE0.md](docs/PHASE0.md)):

| | OpenRevo | zum Vergleich |
|---|---|---|
| sequenziell lesen (`bs=1M`) | 965 MiB/s | vier SSDs parallel: 1074 MiB/s |
| sequenziell schreiben (`bs=1M`) | 414 MiB/s | – |
| 4 KiB zufällig lesen | 5513 IOPS | vier SSDs direkt: 5572 IOPS |

Die niedrige Rate beim Zufallslesen ist eine Grenze der Karte, nicht des
Treibers.

Tests: 21 Modultests je Kernel in User Mode Linux (KASAN, lockdep) auf fünf
Kernelversionen, Layout-Tests im Userspace und als KUnit, Werkzeugtests
gegen ein simuliertes sysfs; auf der Karte fio mit Prüfsummen, ext4 über
Neuladen und Neustart. Noch nicht auf der Karte erprobt: Ausfall einer SSD,
Dauerlast, Kernel-Update, Secure Boot. Vollständig in
[docs/TESTS.md](docs/TESTS.md).

```bash
make -C tests/unit check                      # Layout-Tests
python3 -m unittest discover -s tests/tools   # Werkzeugtests
sh ci/matrix.sh                               # Modultests auf allen Kerneln (ohne root)
```

| Pfad | Inhalt |
|---|---|
| `driver/` | Kernelmodul `openrevo.ko`, Compat-Schicht mit Compile-Probes |
| `tools/` | `revoctl`, `revo-inventory`, `revo-verify-read`, `revo-baseline` |
| `packaging/` | `install.sh`, DKMS-Konfiguration, systemd-Unit, udev-Regeln ([Einzelheiten](packaging/README.md)) |
| `tests/`, `ci/` | Tests und Kernel-Matrix |
| `docs/` | [Betrieb](docs/BETRIEB.md), [Layout](docs/LAYOUT.md), [Phase 0 und Messungen](docs/PHASE0.md), [Tests](docs/TESTS.md), [Protokoll](docs/PROTOKOLL.md), [API-Spike](docs/API-SPIKE.md) |
| `CHANGELOG.md` | Änderungen je Version |
| `OCZ_PLAN.md` | der Plan, nach dem das Projekt gebaut wurde |

## Lizenz

GPL-2.0, siehe [LICENSES/GPL-2.0](LICENSES/GPL-2.0). Aus `raid0.c` oder
`dm-stripe.c` wurde kein Code übernommen; beide dienten als Lesereferenz,
`dm-striped` zusätzlich als Vergleichsimplementierung in den Tests.
