# Phase 0 – Inventar und Baseline

Testsystem: Kubuntu 26.04, Kernel 7.0.0-44-generic, 24.11.2026.
Alle Befehle dieses Abschnitts lesen nur. Seriennummern und WWNs sind als
Kurz-Hash wiedergegeben (`revo-inventory --redact`); die Zuordnung bleibt
eindeutig.

## Status

| Teil | Stand |
|---|---|
| Inventar über sysfs (ohne root) | erledigt, Ergebnis unten |
| Inventarwerkzeug mit dynamischer PCI-Zuordnung | `tools/revo-inventory`, 18 Tests |
| Signaturen (`wipefs -n`) | erledigt: **md-RAID-Superblock auf allen vier Mitgliedern**, siehe unten |
| Baseline (fio lesend, dm-striped read-only) | erster Lauf erledigt, Ergebnis unten; Ursache der Differenz offen |
| SMART der Mitglieder | **offen** |
| `perf`/`blktrace`-Analyse des Engpasses | **offen** |

## Signaturen (24.11.2026, `revo-inventory --signatures`)

Alle vier Mitglieder tragen `linux_raid_member` bei Offset `0x1000`
(md-Superblock Version 1.2), keine OpenRevo-Metadaten.

- Auf der Karte liegt also ein **früheres mdadm-Array**. Ob es noch Daten
  enthält, die gebraucht werden, ist nicht bekannt und vor jedem Schreiben zu
  klären.
- Der md-1.2-Superblock liegt bei 4 KiB – **genau dort, wo OpenRevo seinen
  primären Superblock schreibt.** Eine Initialisierung macht das md-Array
  unzusammensetzbar. `revoctl init` sichert zwar das erste MiB jedes
  Mitglieds, verweigert die Arbeit hier aber ohne `--overwrite-foreign`; der
  Kernel verlangt dafür `confirm=ERASE-FOREIGN-METADATA` statt `ERASE`
  (nach diesem Befund ergänzt, Test `t_foreign_metadata_guard`).

**Nachtrag 25.11.2026:** Das alte md-Array wurde auf Wunsch des Besitzers
entfernt (`mdadm --zero-superblock` auf allen vier Mitgliedern, zuvor `md0`
gestoppt und das Rest-Mapping des Baseline-Laufs entfernt). Kontrolle mit
`revo-inventory --signatures`: `wipefs: (none)` auf allen vier Mitgliedern.
Sicherung des jeweils ersten MiB vor dem Löschen: `~/revo-md-backup/`.

## Baseline, erster Lauf (24.11.2026, `baseline-20261124-191413/`)

fio lesend, `bs=1M`, `iodepth=16`, libaio, O_DIRECT, 30 s.

| Lauf | Durchsatz | Anmerkung |
|---|---|---|
| vier Mitglieder parallel (je ein Job) | 1074 MiB/s gesamt, ca. 268 MiB/s je Mitglied | alle vier bei 99,7 % Auslastung; mittlere Requestgröße 512 KiB (= `max_sectors_kb`) |
| dm-striped, 128-KiB-Chunks, ein Job | 526 MiB/s | Latenz sehr gleichmäßig (30,3 ms ± 1 ms je 1-MiB-Request) |

Einordnung:

- Die Obergrenze von rund 1,07 GiB/s liegt deutlich unter den knapp 2 GB/s
  des PCIe-Links. Der Engpass sitzt also unterhalb, bei den SSDs bzw. mvsas
  (ein einziger Interrupt für die ganze Karte, `queue_depth` 32 je Mitglied).
- Striping halbiert in dieser Messung den Durchsatz. Die beiden Läufe sind
  aber nicht gleich belastet: parallel stehen je Mitglied 16 MiB aus (volle
  NCQ-Tiefe), über das Stripe-Set insgesamt 16 MiB, also nur 4 MiB je
  Mitglied. **Vermutung, nicht gemessen:** die geringere effektive
  Queue-Tiefe je Mitglied erklärt die Differenz, nicht das Striping selbst.
  `revo-baseline -m` variiert dafür Queue-Tiefe und Requestgröße auf beiden
  Seiten.
- Für das Ziel „Gleichstand mit md-raid0“ zählt der Vergleich bei gleicher
  Last. Referenzwert bis auf Weiteres: 526 MiB/s bei `bs=1M`, `iodepth=16`.
- Einstellungen der Mitglieder beim Lauf: Scheduler `mq-deadline`,
  `nr_requests` 256, `read_ahead_kb` 256, Schreibcache an, kein FUA.

### Nachmessung 25.11.2026: Ursache der Differenz

Die Vermutung „Queue-Tiefe“ war falsch: `/dev/revo0` liefert mit
`iodepth=64` ebenfalls 522 MiB/s. Entscheidend ist die Requestgröße an den
Mitgliedern:

| vier Mitglieder parallel | Befehle/s (Karte) | Durchsatz |
|---|---|---|
| `bs=1M` → 512-KiB-Requests | ca. 2100 | 1074 MiB/s |
| `bs=128k`, `iodepth=32` | 4155 | 519 MiB/s |

Die Karte braucht also rund 0,24 ms je 128-KiB-Befehl und 0,48 ms je
512-KiB-Befehl (alle vier Mitglieder zusammen betrachtet): ein hoher fester
Anteil je Befehl. Ein Stripe-Set mit 128-KiB-Chunks zerlegt große Zugriffe
in 128-KiB-Befehle und landet deshalb bei rund 520 MiB/s – dm-striped und
OpenRevo gleichermaßen. **Folgerung: 512 KiB als Chunk-Größe** (= 
`max_sectors_kb` der Mitglieder) sollte sequenziell etwa 1 GiB/s erreichen;
größere Chunks bringen nichts mehr.

**Gemessen am 25.11.2026** nach Neuinitialisierung mit 512-KiB-Chunks:
`/dev/revo0` liest mit `bs=1M`, `iodepth=16` **965 MiB/s** (vorher 526),
das sind 90 % der parallelen Obergrenze von 1074 MiB/s. Abgleich mit den
Mitgliedern (`revo-verify-read`) identisch. Empfehlung für diese Karte:
`revoctl init --chunk-kib 512`.

Schreibtest mit 512-KiB-Chunks (fio, crc32c-Verify, fehlerfrei, Abgleich mit
den Mitgliedern identisch):

| Lauf | Schreiben | Rücklesen |
|---|---|---|
| sequenziell, `bs=1M`, 8 GiB | 414 MiB/s (128 KiB: 403) | 774 MiB/s (128 KiB: 512) |
| zufällig, `bs=4k`, `iodepth=32`, 1 GiB | 99 700 IOPS (in den Schreibcache) | 5526 IOPS |

Sequenzielles Schreiben hängt nicht an der Chunk-Größe. Auffällig sind die
nur rund 5500 IOPS beim 4-KiB-Lesen: Das passt zur Obergrenze von einigen
tausend Lesebefehlen pro Sekunde, die schon die Mitglieder-Messung zeigte.
Gegenprobe (4-KiB-Zufallslesen, 20 s): direkt auf den vier Mitgliedern
(je `iodepth=8`) 5572 IOPS, über `/dev/revo0` (`iodepth=32`) 5513 IOPS. Die
Grenze liegt also unterhalb des Treibers (Karte, SSDs oder mvsas); der
Treiber kostet hier rund 1 %. Woher die Grenze kommt, ist nicht untersucht
(`perf`, `blktrace` offen).

### Baseline mit Variation (25.11.2026, `baseline-20261125-093802/`)

`revo-baseline -m`, vor dem ersten Laden des Moduls, nur lesend, je 30 s.
Erst am 25.11. mittags ausgewertet (die Ausgabe lag im Projektordner).

| Lauf | Durchsatz |
|---|---|
| Mitglieder parallel, `bs=1M`, je `iodepth=16` | 1073 MiB/s |
| Mitglieder parallel, `bs=1M`, je `iodepth=4` | 1069 MiB/s |
| Mitglieder parallel, `bs=512k`, je `iodepth=8` | 1073 MiB/s |
| Mitglieder parallel, `bs=128k`, je `iodepth=32` | 530 MiB/s |
| dm-striped (128 KiB), `bs=1M`, `iodepth=16` | 527 MiB/s |
| dm-striped (128 KiB), `bs=1M`, `iodepth=64` | **935 MiB/s** |
| dm-striped (128 KiB), `bs=4M`, `iodepth=16` | 928 MiB/s |
| dm-striped (128 KiB), `bs=512k`, `iodepth=64` | 739 MiB/s |
| dm-striped (128 KiB), `bs=128k`, `iodepth=64` | 527 MiB/s |

**Das korrigiert eine frühere Aussage.** dm-striped erreicht mit
128-KiB-Chunks bei genügend ausstehenden Zugriffen 935 MiB/s; OpenRevo kam
mit 128-KiB-Chunks und `iodepth=64` nur auf 522 MiB/s. „Gleichstand“ galt
also nur bei `iodepth=16`. Wahrscheinliche Ursache (im Kernel-Quelltext
nachgelesen, nicht gemessen): Bei dm-striped fasst der Scheduler der
Mitglieder benachbarte 128-KiB-Stücke wieder zu 512-KiB-Befehlen zusammen,
sobald sich die Warteschlange füllt. OpenRevo lässt den Block-Layer mit
`bio_split_to_limits()` teilen; der markiert die Teilstücke mit
`REQ_NOMERGE`, und die Markierung bleibt beim Weiterreichen an das Mitglied
erhalten – das Zusammenfassen ist damit abgeschaltet. md-raid0 teilt mit
`bio_submit_split_bioset()` ohne diese Markierung. Mit 512-KiB-Chunks ist
das auf dieser Karte ohne Belang (ein Chunk ist schon ein voller Befehl).

### Nebenwirkung des ersten Laufs (im Skript behoben)

Das Mapping begann bei Sektor 0 der Mitglieder und zeigte damit den
md-Superblock von `sda` bei 4 KiB. udev/mdadm haben daraufhin `md0`
(inaktiv) auf das Mapping gesetzt; das Entfernen des Mappings schlug deshalb
still fehl. Geschrieben wurde nichts (Mapping read-only, md0 inaktiv).
Aufräumen:

```bash
sudo mdadm --stop /dev/md0
sudo dmsetup remove revo-ref-157742
```

Das Skript legt das Mapping jetzt wie OpenRevo ab 1 MiB an (keine alte
Signatur sichtbar), meldet ein fehlgeschlagenes Entfernen laut und startet
nicht, solange ein altes Mapping existiert. Die Zahl von 526 MiB/s stammt
noch aus dem Lauf ab Sektor 0.

## Inventar

```text
Card 0000:06:00.0  [1b85:1041]  OCZ RevoDrive 3 X2 PCIe SSD 240 GB (Marvell SAS Controller) (rev 02)
  subsystem 1b85:1041, revision 0x02, driver mvsas (0.8.16)
  link 5.0 GT/s PCIe x4 (max x8), reset: pm bus, IOMMU group 13
  members: 4 found, 4 expected
    [0] sda  phy 0  6:0:0:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …ac7f54ca  512/512
    [1] sdb  phy 1  6:0:1:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …2005d431  512/512
    [2] sdc  phy 4  6:0:2:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …60cb65ce  512/512
    [3] sdd  phy 5  6:0:3:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …89e9e0f5  512/512
  reported capacity: 480136495104 bytes (447.2 GiB)
```

Befunde gegenüber Abschnitt 2 des Plans:

- **Mitglieder eindeutig erkannt.** Vier Disks hängen unter
  `0000:06:00.0/host6/port-6:N/end_device-6:N/…`. Vier verschiedene
  Seriennummern und vier verschiedene WWNs: die Mitglieder sind als
  unabhängige Geräte ausgewiesen.
- **PHY-Nummern sind 0, 1, 4, 5** (nicht 0–3). Die Mitgliedsreihenfolge bei
  der Initialisierung folgt der PHY-Nummer; auf dieser Karte ergibt das
  dieselbe Reihenfolge wie die SCSI-Target-IDs.
- **Keine Holder, keine Partitionen, nichts gemountet**; `/proc/mdstat` leer.
- **Reset-Methoden:** `pm bus` (kein FLR) – damit ist die offene Frage aus
  dem Plan beantwortet. Ein Reset wird vom Treiber nie ausgelöst.
- **Kapazitätswiderspruch bestätigt:** Der PCI-Name sagt 240 GB, die Summe
  der Mitglieder ist 480,1 GB. Das Werkzeug meldet das als Hinweis und leitet
  die Kapazität ausschließlich aus den Mitgliedern ab. Ob die gemeldeten
  4 × 120 GB physisch vorhanden sind, ist weiterhin **nicht verifiziert**
  (dafür braucht es die freigegebenen Schreibtests aus Phase 5).
- **DISCARD:** die Mitglieder melden Discard-Unterstützung
  (Granularität 512 B, max. 2 GiB). Das Aggregat bietet es in 1.0 bewusst
  nicht an.
- Logische/physische Blockgröße 512/512.
- Systemlaufwerk `nvme0n1` (Samsung 970 EVO Plus) hängt an `0000:09:00.0` und
  wird von keinem Werkzeug dieses Projekts angefasst.

Erwartete Geometrie nach einer Initialisierung mit 128-KiB-Chunks (durch den
Layout-Test `revo_test_capacity_from_members` abgedeckt): 234 439 424 nutzbare
Sektoren pro Mitglied, 937 757 696 Sektoren (447,2 GiB) gesamt.

## Noch auszuführen (root, nur lesend)

```bash
# Details des alten md-Arrays (Level, Größe, Erstellungsdatum)
for d in sda sdb sdc sdd; do sudo mdadm --examine /dev/$d; done

# SMART je Mitglied (ATA-Passthrough über mvsas kann eingeschränkt sein)
for d in sda sdb sdc sdd; do sudo smartctl -x /dev/$d; done   # Namen vorher mit revo-inventory prüfen

# Baseline mit Variation von Queue-Tiefe und Requestgröße (ca. 5 Minuten)
sudo sh tools/revo-baseline -m -t 30
```

`revo-baseline` nimmt die Mitglieder aus dem Inventar (keine festen
Gerätenamen), verweigert die Arbeit bei Holdern, Partitionen oder
unvollständiger Topologie und arbeitet ausschließlich mit `fio --readonly`
und `dmsetup create --readonly`.

Für die Engpassanalyse dieselben Läufe mit `perf record -a -g -- sleep 30`
bzw. `blktrace -d /dev/<mitglied> -w 30` begleiten. Erwartung laut Plan:
PCIe 2.0 x4 begrenzt auf knapp 2 GB/s; wahrscheinlicher Engpass ist das
Interrupt-/Queue-Modell von mvsas oder der SandForce-Controller. Erst die
Messung entscheidet – und legt die Akzeptanzschwelle für Phase 5 fest
(Gleichstand mit md-raid0 „innerhalb weniger Prozent“).

## Backups vor jedem Schreibtest

Vor Phase 5 (und vor `revoctl init` auf der echten Karte) Images aller vier
Mitglieder auf ein separates Medium (4 × 112 GiB), z. B.:

```bash
sudo dd if=/dev/<mitglied> of=/backup/revo-<phy>.img bs=4M status=progress conv=fsync
```

Erst danach und nur mit ausdrücklicher Freigabe schreiben.
