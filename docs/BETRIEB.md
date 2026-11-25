# Betrieb: Bauen, Laden, Initialisieren, Wiederherstellen

Version 0.6 – Entwicklungsversion. Die Schritt-für-Schritt-Anleitung steht
in der [README](../README.md); hier stehen Hintergründe und Einzelheiten.
Was auf der Karte getestet ist: [TESTS.md](TESTS.md).

## Grundsätze

- Das Laden des Moduls verändert nichts und beansprucht nichts.
- Mitglieder werden erst durch einen ausdrücklichen Scan beansprucht.
- Eine Disk `/dev/revoN` entsteht nur für einen vollständigen Satz mit
  gültigen OpenRevo-Metadaten – und immer zuerst schreibgeschützt.
- Geschrieben wird auf die Mitglieder nur (a) durch eine ausdrückliche
  Initialisierung und (b) durch I/O auf `/dev/revoN` nach `revoctl rw`.
- mvsas bleibt unverändert und wird nie entladen oder geblacklistet.

## Bauen

```bash
sudo apt install build-essential linux-headers-$(uname -r)
make -C driver                 # führt zuerst die Compile-Probes aus
make -C driver KDIR=/pfad/zum/kernel-build     # anderer Kernel
```

Ein nacktes `make -C /lib/modules/.../build M=$PWD/driver` genügt **nicht**
(Abweichung vom Plan): die Probes in `driver/compat/` müssen vorher laufen,
das erledigt `driver/Makefile`.

Der Quellbaum liegt hier auf einer CIFS-Freigabe ohne Ausführungsbits.
Skripte deshalb mit `sh`/`python3` aufrufen; für den Modulbau ggf. `driver/`
auf ein lokales Dateisystem kopieren.

## Zustände

| Zustand | Bedeutung | Disk |
|---|---|---|
| `DISCOVERING` | Karte wird gerade zusammengesetzt | – |
| `VALIDATED` | Topologie vollständig und eindeutig, Mitglieder beansprucht, kein OpenRevo-Layout | – |
| `LOCKED` | unvollständige/mehrdeutige Topologie oder nicht vertrauenswürdige Metadaten; Grund in `reason` | – |
| `READ_ONLY` | gültiges Layout, jeder Schreibzugriff wird abgelehnt | ja |
| `ACTIVE` | wie `READ_ONLY`, Schreiben erlaubt | ja |
| `FAILED` → `QUIESCING` → `REMOVED` | Mitglied ausgefallen bzw. Abbau | wird entfernt |

`LOCKED` und `VALIDATED` halten die Mitglieder beansprucht: niemand soll einen
Teilsatz mounten.

## Ablauf auf der Karte

```bash
python3 tools/revo-inventory                 # nur lesen, ohne root
sudo insmod driver/openrevo.ko               # tut noch nichts
sudo python3 tools/revoctl scan              # beansprucht die Mitglieder
python3 tools/revoctl status
```

Bei unbeschriebener Karte ist der Zustand jetzt `VALIDATED`. Initialisieren
(sichert vorher das erste MiB jedes Mitglieds und verlangt die Topologie-ID
als Bestätigung):

```bash
sudo python3 tools/revoctl init revo0 --backup-dir /pfad/auf/anderem/medium
sudo python3 tools/revoctl rw revo0          # erst jetzt beschreibbar
```

Für die RevoDrive 3 X2 ist `--chunk-kib 512` zu empfehlen: Die Karte hat
hohe feste Kosten je Befehl, sequenziell gemessen 965 MiB/s statt 526 MiB/s
mit dem Standard von 128 KiB (siehe [PHASE0.md](PHASE0.md)). Die Chunk-Größe
lässt sich nur durch `revoctl destroy` und erneutes `init` ändern; dabei
gehen die Daten des Arrays verloren.

Liegen an den Metadatenstellen fremde Daten (auf der Referenzkarte: ein
md-Superblock bei 4 KiB), bricht `init` ab und verlangt zusätzlich
`--overwrite-foreign`. Das alte Array ist danach nicht mehr zusammensetzbar.

Danach verhält sich `/dev/revo0` wie eine normale Platte (`revo0p1`, …).
Nach jedem Laden des Moduls ist das Aggregat wieder schreibgeschützt.

```bash
sudo python3 tools/revoctl ro revo0          # nur wenn nichts mehr offen ist
sudo python3 tools/revoctl release revo0     # Mitglieder freigeben
sudo rmmod openrevo
```

### Schnittstelle ohne Werkzeug

| Pfad | Zweck |
|---|---|
| `/sys/module/openrevo/parameters/scan` | beliebigen Wert schreiben: Karten suchen |
| `/sys/module/openrevo/parameters/release` | `revoN` schreiben: Aggregat entfernen |
| `/sys/class/openrevo/revoN/state`, `reason`, `topology`, `members`, `stats` | Status |
| `/sys/class/openrevo/revoN/chunk_sectors`, `array_sectors`, `array_uuid`, `generation` | Layout |
| `/sys/class/openrevo/revoN/writable` | `1`/`0` |
| `/sys/module/openrevo/parameters/destroy` | `revoN <Array-UUID>`: Metadaten eines schreibgeschützten, unbenutzten Arrays löschen und Mitglieder freigeben |
| `/sys/class/openrevo/revoN/initialize` | `confirm=ERASE [chunk_kib=128]`; bei fremden Daten an den Metadatenstellen `confirm=ERASE-FOREIGN-METADATA` |

Modulparameter beim Laden: `scan_on_load=1` (Scan direkt beim Laden),
`test_mode=1` (nur für virtuelle Tests).

## Fehlerverhalten

- Kein eigener Retry. Fehler eines Mitglieds gehen unverändert an den
  Aufrufer; Timeouts und Resets bleiben bei SCSI-EH und libata.
- Fällt ein Mitglied weg (Hot-Unplug, `delete`, Kartenausfall), wird das
  Aggregat sofort als tot markiert, neue I/Os scheitern, die übrigen
  Mitglieder werden freigegeben. Kein degradierter Betrieb, kein Rebuild.
- RAID 0 hat keine Redundanz: ein defektes Mitglied bedeutet Datenverlust.
- SMART: pro Mitglied über die sichtbaren `sd`-Geräte
  (`smartctl -x /dev/sdX`); es gibt keine aggregierten Werte.

## Wiederherstellung ohne das Modul

Das Layout entspricht `dm-striped` mit Offset 2048. Daten sind daher mit
Bordmitteln lesbar, z. B. bei vier Mitgliedern und 128-KiB-Chunks (bei
512-KiB-Chunks `1024` statt `256`):

```bash
# <laenge> = array_sectors aus den Metadaten bzw. 4 × member_data_sectors
sudo dmsetup create revo-rescue --readonly --table \
  "0 <laenge> striped 4 256 /dev/<m0> 2048 /dev/<m1> 2048 /dev/<m2> 2048 /dev/<m3> 2048"
```

Reihenfolge `<m0>…<m3>` = `member_index` aus den Metadaten (nach der
Initialisierung identisch mit der PHY-Reihenfolge, die `revo-inventory`
zeigt). Die Tests prüfen diese Gleichheit bytegenau in beide Richtungen.

Metadaten zurückspielen: `revoctl init` legt je Mitglied
`…-first-MiB.img` ab; `dd if=… of=/dev/<mitglied> bs=1M count=1 conv=fsync`
stellt den Zustand vor der Initialisierung wieder her (nur bei freigegebenem
Aggregat).

## Bekannte Einschränkungen (0.6)

- **Kein Ruhezustand (Suspend) mit dieser Karte.** Der Stock-Treiber `mvsas`
  hat keine Suspend/Resume-Unterstützung (nur `probe` und `remove`). Test am
  25.11.2026 mit freigegebenem Array, also ohne Beteiligung von OpenRevo am
  I/O: Nach 30 s Suspend-to-RAM sahen die Mitglieder unverändert aus
  (`running`, keine Kernel-Meldung), der erste Lesezugriff auf `/dev/sda`
  hat den Rechner aber vollständig eingefroren; nur ein harter Neustart
  half, das Kernel-Log enthält keine Spur. Das betrifft die Karte unter
  jedem Treiber (auch md/dm). Abhilfe: Ruhezustand auf dem Rechner
  abschalten, solange die Karte eingebaut ist:
  `sudo systemctl mask sleep.target suspend.target hibernate.target hybrid-sleep.target suspend-then-hibernate.target`.
  Hibernate ist ungetestet und aus demselben Grund als unsicher anzusehen.

- Kein DISCARD/TRIM, kein WRITE ZEROES (Aggregat meldet beides nicht).
- Keine I/O-Statistik auf `revoN` (`iostat` zeigt Nullen): der Remap-Pfad hat
  bewusst keinen Completion-Hook. Die Mitglieder zeigen ihre Statistik.
- Fehlermeldungen höherer Schichten nennen nach dem Remap ggf. das Mitglied
  (`sdX`) statt `revoN`.
- NOWAIT-I/O über eine Chunk-Grenze liefert `EAGAIN` (Block-Layer-Verhalten).
- Kein Booten von `revoN`, keine initramfs-Integration. Start beim Booten
  nur über die ausdrücklich eingeschaltete `openrevo.service`.
- `blkid`/`wipefs` erkennen die Mitglieder nicht als belegt.
- Mitglieder bleiben für root über nicht-exklusive Öffnung erreichbar, sofern
  nicht mit `bdev_allow_write_mounted=0` gebootet wird.
- Seriennummer/WWN prüft `revo-inventory` im Userspace; der Kernel erkennt
  vertauschte oder geklonte Mitglieder über die Metadaten-Identität.
- Nur `1b85:1041` (vier Mitglieder) ist freigeschaltet.
- Controller-Reset ist ungetestet.

## Feste Installation und Start beim Booten

Siehe [packaging/README.md](../packaging/README.md): `packaging/install.sh`
richtet DKMS, die Werkzeuge und `openrevo.service` ein; `revoctl autostart`
legt fest, welche Arrays die Unit beim Booten hochbringt. Ohne diesen
ausdrücklichen Eintrag geschieht weiterhin nichts von selbst.
