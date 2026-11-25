# Protokoll

Chronologischer Ablauf der Arbeit an OpenRevo: was gebaut, gemessen und am
Rechner verändert wurde. Code-Änderungen im Einzelnen zeigt die
Git-Historie, zusammengefasst in [CHANGELOG.md](../CHANGELOG.md).

Testsystem: Ubuntu mit Kernel 7.0.0-44-generic, GCC 15.2, Secure Boot aus.
Karte: OCZ RevoDrive 3 X2 (PCI 1b85:1041, `0000:06:00.0`), vier SSDs hinter
dem Stock-Treiber mvsas, je 234 441 648 Sektoren, an PHY 0/1/4/5.

## Zur Git-Historie

Das Repository wurde erst am 25.11.2026 nach den Hardware-Tests angelegt.
Die Commits sind **nachträglich aufgebaut**, und zwar aus zwei Quellen:

- **Sicherungskopien der Sitzung.** Für 14 Dateien (Treiberquellen,
  `tools/revoctl`, `tools/revo-inventory`, `tests/virtual/run.py`,
  `README.md`, `docs/TESTS.md`) lagen Kopien mit Zeitstempel vor, jeweils
  vom Stand zu Beginn eines Arbeitsschritts. Diese Stände sind bytegenau in
  der Historie enthalten.
- **Zurückgerechnete Änderungen.** Die übrigen Code-Stände wurden aus dem
  Endstand zurückgerechnet, indem die im Sitzungsprotokoll festgehaltenen
  Änderungen rückwärts angewendet wurden. Für die 14 Dateien oben stimmt das
  Ergebnis an jedem Zeitpunkt mit den Sicherungskopien überein.

Was die Historie zeigt und was nicht:

- Die Commits tragen den Zeitpunkt der ursprünglichen Arbeit (UTC), auf den
  Arbeitsschritt genau, nicht auf die Minute. Die erste Umsetzung vom
  24.11. (15:19 bis 19:12 Uhr) ist nur als Endstand von 19:12 Uhr bekannt;
  ihre sieben Commits sind nach Bestandteilen gegliedert, nicht nach der
  Reihenfolge des Schreibens.
- `README.md` und `docs/TESTS.md` sind in allen Zwischenständen enthalten.
- Von `docs/BETRIEB.md`, `docs/PHASE0.md`, `docs/LAYOUT.md`,
  `docs/API-SPIKE.md`, `packaging/README.md`, `CHANGELOG.md` und diesem
  Protokoll sind keine Zwischenstände erhalten; sie stehen mit dem Stand
  vom 25.11. in der Historie.
- `revo-verify-read` ist nur in der korrigierten Fassung enthalten.
- Änderungen am Rechner selbst (fstab, udev, systemd, die SSDs) stehen
  nicht in Git, sondern in der Tabelle am Ende dieses Protokolls.

## 24.11.2026 – Umsetzung des Plans (Version 0.5.0)

Ohne root-Rechte, Projektordner auf einer CIFS-Freigabe.

- Phase 0: Inventar der Karte über sysfs (nur lesend).
- Phasen 1–4: Treiber, Compat-Schicht, Werkzeuge und Tests geschrieben.
- Tests ohne root in User Mode Linux mit KASAN und lockdep; Kernelquellen
  und Testkernel unter `~/.cache/openrevo` (ca. 14 GB).
- Ergebnis: 19 Modultests bestanden auf 6.12.119, 6.18.65, 7.0.14, 7.3.6,
  7.4-rc4; Modulbau gegen den Host-Kernel ohne Warnung.
- Nicht gelaufen: alles auf der echten Karte außer dem Inventar; Clang,
  sparse, fio.

Am Rechner verändert: nichts außerhalb des Projektordners und
`~/.cache/openrevo`.

## 24.11.2026 abends – erste Befehle mit root (vom Besitzer ausgeführt)

Ab hier führte der Besitzer alle root-Befehle selbst im Terminal aus; die
Ausgaben wurden ausgewertet.

| Zeit | Schritt | Ergebnis |
|---|---|---|
| | `apt install fio blktrace flex bison` | installiert |
| 19:14 | `revo-baseline -t 30` | Mitglieder parallel 1074 MiB/s, dm-striped (128 KiB) 526 MiB/s |
| | `revo-inventory --signatures` | **md-RAID-Superblock auf allen vier Mitgliedern** |

Nebenwirkung: Das Referenz-Mapping des Skripts blieb bestehen, weil mdadm
ein inaktives `md0` daraufgesetzt hatte. Nichts wurde geschrieben. Skript
korrigiert; Schutz fremder Metadaten im Treiber ergänzt (20 Tests, alle
fünf Kernel).

## 25.11.2026 – Hardware-Tests

### Vorbereitung

| Zeit | Schritt | Ergebnis |
|---|---|---|
| | `mdadm --stop /dev/md0`, `dmsetup remove revo-ref-157742` | Reste entfernt |
| | erstes MiB jeder SSD nach `~/revo-md-backup` gesichert | vier Dateien |
| | **`mdadm --zero-superblock` auf sda–sdd** (Wunsch des Besitzers) | altes md-Array entfernt, `wipefs: (none)` |
| 09:38 | `revo-baseline -m` | siehe PHASE0.md (erst mittags ausgewertet) |

### Erstes Laden auf der Karte (Modul 0.5.0 aus `/tmp/openrevo-build`)

| Zeit | Schritt | Ergebnis |
|---|---|---|
| 10:44 | `insmod`, `revoctl scan` | PCI-Erkennung findet die Karte, vier Mitglieder in PHY-Reihenfolge, `VALIDATED`, nichts geschrieben |
| | `revoctl init` (128 KiB), Sicherung nach `~/revo-backup` | `/dev/revo0`, 447,2 GiB, `READ_ONLY` |
| 10:51 | `revo-verify-read`, fio lesend | Daten identisch; 526 MiB/s |
| 10:55 | `revoctl rw`, fio-Verify 8 GiB sequenziell und 2 GiB zufällig | fehlerfrei; Schreiben 403 MiB/s |
| | `revo-verify-read` | **Fehlalarm** (gepufferter Vergleich); nach Korrektur identisch |
| | fio lesend, `iodepth=64` | 522 MiB/s – Vermutung „Queue-Tiefe“ widerlegt |
| | fio auf den Mitgliedern, `bs=128k` | 519 MiB/s bei 4155 Befehlen/s – die Requestgröße entscheidet |

### Wechsel auf 512-KiB-Chunks

| Zeit | Schritt | Ergebnis |
|---|---|---|
| | Modul neu gebaut (mit `destroy`), neu geladen | Array wird als `READ_ONLY` wiedererkannt |
| | `revoctl destroy`, `revoctl init --chunk-kib 512`, Sicherung nach `~/revo-backup-2` | neues Array, UUID `59fbfd9e-…` |
| | fio lesend | **965 MiB/s** |
| 11:14 | fio-Verify 8 GiB sequenziell, 1 GiB zufällig (4 KiB) | fehlerfrei; 414 MiB/s schreiben, 774 MiB/s rücklesen; 99 700 / 5526 IOPS |
| | 4-KiB-Zufallslesen: Mitglieder direkt gegen Array | 5572 gegen 5513 IOPS – Grenze liegt unterhalb des Treibers |

### Dateisystem

| Zeit | Schritt | Ergebnis |
|---|---|---|
| | `mkfs.ext4 -L revo /dev/revo0`, einhängen unter `/mnt/revo` | UUID `a9a84f37-…` |
| | 4 GiB Zufallsdaten, zweimal `/usr/share/doc`, SHA-256-Liste in `/root/revo-sums.txt` | 28 979 Dateien |
| | aushängen, Modul entladen und neu laden, `fsck -fn`, Summen prüfen | sauber, alle Summen stimmen |

### Feste Installation (Version 0.6.0)

| Zeit | Schritt | Ergebnis |
|---|---|---|
| 11:37 | `packaging/install.sh` | DKMS baut und signiert, Modul 0.6.0 installiert |
| | `revoctl autostart revo0 rw`, `systemctl enable --now openrevo.service` | Array `ACTIVE` |
| | fstab-Zeile für `/mnt/revo` ergänzt, eingehängt | Summen stimmen |
| 11:41 | **1. Neustart** | Array kommt hoch; **Einhängen scheitert** nach 90 s (kein `by-uuid`-Link für `revo*`) |
| 11:46 | udev-Regel ergänzt, `install.sh` erneut | Links vorhanden |
| 11:52 | **2. Neustart** | Unit nach 2,3 s fertig, `fsck` und Einhängen automatisch |

### Suspend-Test

| Zeit | Schritt | Ergebnis |
|---|---|---|
| | `/mnt/revo` ausgehängt, `openrevo.service` gestoppt (Array freigegeben) | |
| 11:59 | `rtcwake -m mem -s 30` | Rechner wacht auf, Mitglieder sehen normal aus, keine Kernel-Meldung |
| | `dd … iflag=direct` auf die Mitglieder | „Invalid input“, ohne Spur im Kernel-Log (nicht geklärt) |
| 12:01 | fio lesend auf `/dev/sda` | **Rechner friert vollständig ein**, harter Neustart nötig, kein Kernel-Log |
| 12:03 | Neustart | Array und Dateisystem kommen von selbst zurück |

Einordnung: mvsas hat keine Suspend/Resume-Routine; OpenRevo hielt die
Mitglieder zu dem Zeitpunkt nicht. Folge: Ruhezustand abgeschaltet. Die
weiteren Stufen des Tests entfielen.

### Abschluss

- Sleep-Targets maskiert, `/mnt/revo` dem Benutzer übergeben, Schreibtest
  als Benutzer in Ordnung.
- Git-Repository angelegt.

## Was am Rechner verändert wurde

| Ort | Änderung | Rückgängig |
|---|---|---|
| SSDs der Karte | md-Superblöcke gelöscht; OpenRevo-Metadaten bei 4 KiB und 512 KiB; ext4 auf dem Array | Sicherungen der ersten MiB in `~/revo-md-backup`, `~/revo-backup`, `~/revo-backup-2`; `revoctl destroy` |
| Pakete | `fio`, `blktrace`, `flex`, `bison` | `apt remove` |
| `/usr/src/openrevo-0.6.0`, `/var/lib/dkms/openrevo`, `/lib/modules/…/updates/dkms/openrevo.ko.zst` | DKMS-Modul | `packaging/install.sh --uninstall` |
| `/usr/local/sbin/` | `revoctl`, `revo-inventory`, `revo-verify-read` | wie oben |
| `/etc/systemd/system/openrevo.service` | Unit, eingeschaltet | wie oben |
| `/etc/udev/rules.d/60-openrevo-storage.rules` | udev-Regel | wie oben |
| `/etc/openrevo/arrays.conf` | Array-UUID mit `rw` | Datei löschen oder `revoctl autostart revo0 off` |
| `/etc/fstab` | eine Zeile für `/mnt/revo` | Zeile löschen |
| `/mnt/revo` | Einhängepunkt, gehört dem Benutzer | |
| systemd | `sleep`, `suspend`, `hibernate`, `hybrid-sleep`, `suspend-then-hibernate` maskiert | `systemctl unmask …` |
| `/root/revo-sums.txt` | Prüfsummen der Testdaten | löschen |
| `~/.cache/openrevo` | Kernelquellen und Testkernel, ca. 14 GB | löschen |

Nicht angefasst: das Systemlaufwerk `nvme0n1`; mvsas (unverändert, nicht
geblacklistet); Firmware der Karte.

## Offen

- Kernel-Update: baut DKMS das Modul von selbst neu? (Prüfung beim nächsten
  Systemupdate: `dkms status`, nach dem Neustart `revoctl status` und
  `findmnt /mnt/revo`.)
- Ausfall eines Mitglieds und Dauerlast auf der echten Karte.
- `REQ_NOMERGE` nach dem Split (siehe PHASE0.md): Korrektur und Messung.
- Ursache der niedrigen Lesegrenze der Karte; SMART; Vergleich mit md-raid0;
  Clang- und sparse-Bau; Secure Boot.
