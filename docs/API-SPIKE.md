# API-Spike: Kernel-Schnittstellen, Compat, Variante B

Geprüft gegen die Quellen von 6.12.119, 6.18.65, 7.0.14, 7.3.6 und 7.4-rc4
sowie gegen die Header und `Module.symvers` von Ubuntu 7.0.0-44-generic.
Ergebnisse der Builds und Tests: [TESTS.md](TESTS.md).

## Arbeitsannahmen aus dem Plan

| Annahme | Ergebnis |
|---|---|
| Bio-basiertes Frontend über `submit_bio` in `block_device_operations` | bestätigt, im ganzen Fenster unverändert |
| „Der Block-Layer splittet“ über `chunk_sectors` | bestätigt, aber: ein bio-basierter Treiber muss `bio_split_to_limits()` selbst aufrufen (wie md und dm) |
| Limits über Stacking-Helfer | `blk_set_stacking_limits()` + `queue_limits_stack_bdev()`; `blk_alloc_disk(&lim, node)` validiert sie |
| Exklusiver Claim mit Holder | `bdev_file_open_by_dev(devt, mode, holder, &holder_ops)` |
| `blk_mark_disk_dead()` | vorhanden, `EXPORT_SYMBOL_GPL` |
| Untergrenze 6.12 | bestätigt: baut und besteht alle Tests |
| Remap ohne Klon und ohne Completion | möglich (Vorbild: raid0 vor Einführung der md-I/O-Statistik). Folge: keine I/O-Statistik auf `revoN`, siehe unten |

## Abweichungen und Befunde

1. **`block_class` und `disk_type` sind nicht exportiert.** Die Discovery
   erkennt Disks deshalb über die Namen von Klasse (`block`) und Gerätetyp
   (`disk`) statt über Zeigervergleiche. Keine privaten Symbole.
2. **Holder-Callbacks müssen `bd_holder_lock` selbst freigeben.**
   `bdev_mark_dead()` ruft `->mark_dead()` mit gehaltenem Lock auf. Der
   Callback tut nur das Nötigste (I/O sperren, Arbeit einplanen); der Abbau
   läuft in einem Workqueue-Kontext.
3. **`->free_disk()` wird nur für Disks aufgerufen, die `GD_ADDED` erreicht
   haben.** Der Fehlerpfad von `device_add_disk()` gibt die Kartenreferenz
   daher selbst frei.
4. **`percpu_ref` und „keine eigene Completion“ widersprechen sich** im Plan:
   Eine Referenz bis zur Completion bräuchte einen Completion-Hook. Umgesetzt:
   - `percpu_ref` deckt den Aufenthalt *im* Treiber ab (inklusive des
     PREFLUSH-Pfads, der über einen Workqueue läuft);
   - auf I/O, das bereits an ein Mitglied übergeben wurde, wartet der Abbau
     durch Einfrieren und Auftauen der Mitglieds-Queue
     (`blk_mq_freeze_queue()`), also ohne Kosten im Hot Path.
5. **PREFLUSH mit Daten braucht einen Workqueue.** Innerhalb von
   `->submit_bio()` werden weitergereichte BIOs nur auf `current->bio_list`
   gesammelt; man kann dort nicht auf die Flushes warten. Ablauf: Flush an
   alle Mitglieder → Completion → Workqueue → Daten-BIO ohne PREFLUSH. Das
   ist neben dem leeren Flush der einzige Pfad mit Allokation.
6. **FUA erreicht bio-basierte Treiber immer**, auch wenn das Aggregat es
   nicht anbietet. Es wird mit dem Daten-BIO durchgereicht; Mitglieder ohne
   natives FUA emulieren es in der blk-mq-Flush-Maschinerie.
7. **`bio_check_ro()` warnt nur.** Der Block-Layer lehnt Schreibzugriffe auf
   eine read-only-Disk nicht verlässlich ab; der Treiber prüft selbst.
8. **NOWAIT-BIOs werden vom Block-Layer nicht gesplittet** (`-EAGAIN`).
   NOWAIT-I/O über eine Chunk-Grenze fällt also auf den blockierenden Pfad
   des Aufrufers zurück. Das gilt genauso für md-raid0.
9. **`BLK_OPEN_RESTRICT_WRITES`** wird beim Claim gesetzt. Mit dem
   Boot-Parameter `bdev_allow_write_mounted=0` verweigert der Kernel dann
   fremde Schreib-Öffnungen der Mitglieder – auch für root. Ohne den Parameter
   bleibt es bei der im Plan genannten Einschränkung von Variante A.
10. **scsi_debug:** alle Targets eines Hosts teilen sich einen Speicher,
    verhalten sich also wie geklonte Platten. Der Topologie-Test nutzt genau
    das für die Duplikat-Erkennung; I/O-Tests verwenden einen Host pro Platte.

## Bruchstellen im Fenster 6.12 … 7.4-rc

| Bruch | geändert | Behandlung |
|---|---|---|
| `blk_mq_freeze_queue()` gibt memalloc-Flags zurück | nach 6.12 | Probe `freeze_memflags` → `revo_compat_drain_queue()` |
| `queue_limits.max_hw_wzeroes_unmap_sectors` | nach 6.12 | Probe `lim_wzeroes_unmap` → `revo_compat_clear_wzeroes_unmap()` |
| `crc32c()` wandert von `<linux/crc32c.h>` (Modul `libcrc32c`) nach `<linux/crc32.h>` | nach 6.12 | `compat/revo_crc32c.h` mit `__has_include` |
| `bio_split()` liefert `ERR_PTR` statt `NULL`/`BUG` | nach 6.12 | `IS_ERR_OR_NULL()`, kein Schalter nötig |
| `alloc_workqueue()` warnt ohne `WQ_PERCPU`/`WQ_UNBOUND` (`WQ_PERCPU` gibt es in 6.12 nicht) | 7.3 (aufgefallen) | `WQ_UNBOUND`, überall vorhanden |

Probes sind echte Kompilierversuche gegen den Zielkernel
(`driver/compat/probe.sh`), keine `LINUX_VERSION_CODE`-Vergleiche. Außerhalb
von `driver/compat/` gibt es keinen versionsabhängigen Code.

## Genutzte Kernel-Symbole

Vollständige, aus dem gebauten Modul erzeugte Liste: [SYMBOLS.txt](SYMBOLS.txt)
(`make -C driver symbols`). Ausschließlich exportierte Symbole. Abhängigkeiten
auf Modulebene: `scsi_mod` (`scsi_is_sdev_device`, `scsi_host_lookup`),
`scsi_transport_sas` (`scsi_is_sas_rphy`, für die PHY-Nummer), vor 6.15
zusätzlich `libcrc32c`.

## Variante B (Mitglieder ohne `sd`-Geräte) – Ergebnis des Spikes

**Machbar mit kleinem, isoliertem mvsas-Patch; nicht Teil von 1.0.**

- mvsas verwendet in `mv_init.c` das Makro `LIBSAS_SHT_BASE`, das
  `.sdev_configure = sas_sdev_configure` setzt. Ein Patch würde stattdessen
  `LIBSAS_SHT_BASE_NO_SLAVE_INIT` plus einen eigenen `sdev_configure`-Wrapper
  verwenden, der für die OCZ-IDs `sdev->no_uld_attach = 1` setzt – derselbe
  Mechanismus wie in `hpsa`, `mpt3sas`, `ipr`, `myrb`. Umfang: etwa 20 Zeilen
  in einer Datei.
- Kosten wie im Plan erwartet: (a) ein out-of-tree gebautes mvsas pro Kernel
  (der Hook heißt in 6.12 noch `device_configure`, also eine weitere Bruchstelle),
  (b) ohne `sd` müssen READ/WRITE/SYNCHRONIZE CACHE als Passthrough-Requests
  selbst gebaut werden – das ersetzt den gesamten jetzigen I/O-Pfad,
  (c) Kapazität, Schreibcache- und FUA-Erkennung, die heute `sd` liefert,
  müssten nachgebaut werden.
- Empfehlung: nicht verfolgen. Den praktischen Nutzen (kein versehentlicher
  Zugriff auf die Mitglieder) liefert Variante A zusammen mit
  `bdev_allow_write_mounted=0` und der udev-Regel weitgehend ohne Fork.

Es existiert bewusst kein Patch in `patches/`.
