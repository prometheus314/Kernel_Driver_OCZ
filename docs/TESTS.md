# Testprotokoll

Stand 25.11.2026, Version 0.6.0.

## Was gelaufen ist

| Ebene | Umfang | Ergebnis |
|---|---|---|
| Layout-Bibliothek, Userspace mit ASan/UBSan (`make -C tests/unit check`) | 13 Fälle | bestanden |
| Layout-Bibliothek, KUnit im Kernel (dieselbe Datei) | 13 Fälle, auf jedem Matrix-Kernel | bestanden |
| Inventarwerkzeug gegen simulierte sysfs-Bäume | 18 Fälle | bestanden |
| `revoctl autostart/up/down` gegen simuliertes sysfs | 10 Fälle | bestanden |
| DKMS-Bau (`dkms build`, ohne root, eigener Baum) gegen Ubuntu 7.0.0-44 | – | Modul gebaut |
| Modultests in User Mode Linux mit KASAN, lockdep, DEBUG_OBJECTS, DEBUG_ATOMIC_SLEEP | 21 Tests je Kernel | bestanden auf allen fünf Kerneln |
| Modulbau gegen Ubuntu 7.0.0-44-generic, GCC 15.2, `W=1` | – | ohne Warnung |
| `checkpatch.pl --strict` | Treiberquellen | keine Fehler außer zwei Fehlalarmen zur `__has_include`-Zeile in `compat/revo_crc32c.h`; die `kmalloc_obj`-Hinweise sind bewusst nicht umgesetzt (gibt es nicht in jedem 6.12) |

### Kernel-Matrix

| Kernel | Rolle | Bau (`W=1`) | 21 Modultests | Compat-Schalter |
|---|---|---|---|---|
| 6.12.119 | Untergrenze, LTS | ok | bestanden | keiner gesetzt (alte API-Pfade) |
| 6.18.65 | LTS | ok | bestanden | beide gesetzt |
| 7.0.14 | Entwicklungsbasis | ok | bestanden | beide gesetzt |
| 7.3.6 | nächste Serie | ok | bestanden | beide gesetzt |
| 7.4-rc4 | Mainline, Frühwarnung | ok | bestanden | beide gesetzt |

7.3 ist laut kernel.org (24.11.2026) als „stable“ geführt, noch nicht als
„longterm“; die Annahme des Plans, 7.3 werde die nächste LTS-Version, ist
weiterhin unbestätigt.

### Die 21 Modultests (`tests/virtual/run.py`)

Nach jedem Test wird das Kernel-Log auf KASAN-, lockdep-, WARN- und
BUG-Meldungen geprüft; das Modul wird in jedem Test neu geladen und entladen.

| Test | prüft |
|---|---|
| `t_kunit_layout` | Layout-Tests im Kernel |
| `t_load_is_inert` | Laden und Scan beanspruchen nichts |
| `t_test_mode_gate` | Test-Provider ohne `test_mode=1` gesperrt |
| `t_blank_set_claimed_no_disk` | leerer Satz: `VALIDATED`, exklusiv beansprucht (auch gegen dm), keine Disk, kein Byte verändert; falsche Bestätigung abgelehnt |
| `t_foreign_metadata_guard` | fremde Daten an der Metadatenstelle (z. B. md-Superblock): einfache Bestätigung abgelehnt, nichts geschrieben |
| `t_destroy_and_reinit` | Auflösen nur schreibgeschützt, ungeöffnet und mit UUID; danach Mitglieder leer, Neuinitialisierung mit anderer Chunk-Größe |
| `t_read_only_rejects_writes` | `READ_ONLY`: Schreibzugriffe scheitern, Mitglieder unverändert, kein Discard/Write-Zeroes |
| `t_stripe_vs_dm_reference` | 4 Mitglieder, 128 KiB: bytegenau gegen dm-striped, in beide Richtungen |
| `t_stripe_vs_dm_matrix` | 2/3/4/5/8 Mitglieder, 4 KiB … 512 KiB Chunks, bytegenau gegen dm-striped |
| `t_unequal_members` | ungleiche Kapazitäten: Begrenzung auf das kleinste Mitglied |
| `t_split_fallback` | defensiver Split-Pfad ohne Chunk-Limit: Daten korrekt, Pfad wurde benutzt |
| `t_no_fallback_with_limits` | mit Limits splittet der Block-Layer, Rückfall bleibt unbenutzt; Flush kommt an |
| `t_filesystem_persistence` | ext4: Journal-Commits (PREFLUSH+Daten), Freigabe bei Benutzung verweigert, Daten nach Modul-Neuladen intakt, danach wieder read-only |
| `t_metadata_damage` | eine Kopie defekt (ok), beide defekt, gelöschtes Mitglied, fremdes Array, geklontes Mitglied, 3 von 4, vertauschte Reihenfolge, Einzelgerät |
| `t_member_write_errors` | Schreibfehler eines Mitglieds (dm-flakey) erreichen den Aufrufer als EIO, kein stiller Erfolg |
| `t_two_cards_scsi_topology` | zwei simulierte Karten (SCSI-Hosts) getrennt, Port-Reihenfolge; doppelte Mitglieder erkannt und gesperrt |
| `t_two_cards_data_isolation` | zwei aktive Arrays ohne Vermischung |
| `t_nowait_and_reads` | NOWAIT-I/O: korrekt oder EAGAIN |
| `t_missing_member` | fehlendes Mitglied: `LOCKED`, nicht initialisierbar; nach Rescan vollständig |
| `t_member_removal_under_io` | Mitglied verschwindet unter Schreiblast: Fehler, kein Hänger, Array entfernt, übrige Mitglieder frei |
| `t_member_removal_mounted` | dasselbe unter gemountetem ext4; Modul danach sauber entladbar |

Die Tests haben während der Entwicklung zwei echte Eigenheiten aufgedeckt, die
jetzt gezielt geprüft werden: geteilte Speicher von scsi_debug-Targets
(= geklonte Platten) und die Workqueue-Warnung neuerer Kernel.

## Was nicht gelaufen ist

- **Auf der echten Karte nur gelesen:** sysfs-Inventar, Signaturen und ein
  Baseline-Lauf (siehe [PHASE0.md](PHASE0.md)). Das Modul wurde am
  25.11.2026 erstmals auf dem Zielsystem geladen (Ubuntu 7.0.0-44) und hat
  gescannt: PCI-Discovery findet die Karte `0000:06:00.0`, vier Mitglieder in
  der Reihenfolge PHY 0/1/4/5, Zustand `VALIDATED`, keine Disk, keine
  Kernel-Warnung. Am selben Tag initialisiert (128-KiB-Chunks,
  447,2 GiB, Metadaten auf allen Mitgliedern `ok/ok`) und lesend geprüft:
  `tools/revo-verify-read` vergleicht 2000 Zufallsbereiche (1,4 GiB) über
  `/dev/revo0` mit den Mitgliedern – identisch. Lesedurchsatz 526 MiB/s
  (`bs=1M`, `iodepth=16`), gleich dem dm-striped-Referenzlauf (526 MiB/s);
  `split_fallback` blieb 0. Schreibtest mit fio-Verify (crc32c): 8 GiB
  sequenziell (403 MiB/s) und 2 GiB zufällig in 256-KiB-Blöcken, fehlerfrei;
  anschließender Abgleich mit den Mitgliedern identisch. Wiedererkennen
  nach Modul-Neuladen, `revoctl destroy` und Neuinitialisierung mit
  512-KiB-Chunks: in Ordnung, Lesedurchsatz danach 965 MiB/s. ext4 auf
  `/dev/revo0`: 4 GiB Zufallsdaten und rund 29 000 Dateien geschrieben,
  Modul entladen und neu geladen, `fsck -fn` sauber, alle SHA-256-Summen
  stimmen, PREFLUSH+Daten-Pfad benutzt. Zwei echte Neustarts mit
  DKMS-Modul und `openrevo.service`: Array kommt von selbst hoch; das
  automatische Einhängen klappte erst mit der udev-Regel
  `60-openrevo-storage.rules` (siehe packaging/README.md). Noch offen auf
  der Karte: Fehler- und Entfernpfade, Dauerlast, Kernel-Update.
- **Suspend/Resume: nicht bestanden, Ursache unterhalb von OpenRevo.** Mit
  freigegebenem Array 30 s Suspend-to-RAM; danach friert der erste
  Lesezugriff auf ein Mitglied den Rechner ein (harter Neustart nötig, kein
  Kernel-Log). `mvsas` hat keine Resume-Routine. Das Dateisystem war vorher
  ausgehängt und kam nach dem Neustart sauber zurück. Folgerung in
  [BETRIEB.md](BETRIEB.md): Ruhezustand abschalten.
- SMART und die Engpassanalyse (`perf`, `blktrace`): offen.
- **Durchsatzvergleich nur lesend und nur gegen dm-striped.** Gleichstand
  mit 128-KiB-Chunks bei `iodepth=16`; bei `iodepth=64` war dm-striped
  deutlich schneller (935 gegen 522 MiB/s, siehe [PHASE0.md](PHASE0.md)).
  Mit 512-KiB-Chunks gegen dm-striped nicht verglichen. Gegen md-raid0 und
  schreibend ungemessen.
- **fio-Verify:** `fio` ist nicht installiert; die Datenprüfung macht ein
  eigener Verifizierer (Zufalls-Extents, O_DIRECT und gepuffert, Vergleich des
  gesamten Geräts mit einem Sollabbild und mit dm-striped).
- **Clang, sparse, KCSAN:** nicht gelaufen (Clang und sparse nicht
  installiert; KCSAN gibt es für UML nicht). Der GitHub-Workflow in
  `.github/workflows/ci.yml` ist ungetestet.
- **`bdev_allow_write_mounted=0`**, Controller-Reset,
  Stromausfall, Secure-Boot-Signierung: ungetestet.
- **SMP-Nebenläufigkeit:** UML läuft mit einer CPU; lockdep prüft die
  Lock-Ordnung, echte Parallelität auf mehreren Kernen ist ungeprüft.
- md-raid0 als zweite Referenz (nur dm-striped verglichen).

## Reproduzieren

```bash
make -C tests/unit check
python3 -m unittest discover -s tests/tools
sh ci/matrix.sh 6.12.119 6.18.65 7.0.14 7.3.6 7.4-rc4
```

`ci/matrix.sh` lädt die Kernelquellen nach `~/.cache/openrevo` (ca. 8 GB für
fünf Kernel plus Builds) und braucht `flex`, `bison`, `bc`, `dmsetup`,
`e2fsprogs`. Auf dem Testsystem sind `flex`/`bison` nicht installiert; in der
Sitzung wurden sie per `apt-get download` + `dpkg -x` in ein temporäres
Verzeichnis entpackt. Dauerhaft: `sudo apt install flex bison`.

Die Tests lassen sich auch direkt als root fahren
(`python3 tests/virtual/run.py --module driver/openrevo.ko`); sie benutzen nur
Loop-, device-mapper- und scsi_debug-Geräte. Auf dem Rechner mit der echten
Karte ist UML trotzdem die bessere Wahl.
