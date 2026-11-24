# OpenRevo v1 – Datenlayout auf den Mitgliedern

Stand: Format festgelegt für 0.5. Implementierung: `driver/revo_layout.[ch]`,
Tests: `driver/revo_layout_test.c` (KUnit und Userspace).

Das Format ist **nicht** das originale OCZ-VCA-Layout und behauptet keine
Kompatibilität damit. Alte Daten werden nie als OpenRevo-Layout interpretiert:
ohne gültige Magic und Prüfsumme gilt ein Mitglied als „ohne Layout“.

## Aufteilung eines Mitglieds

Alle Angaben in 512-Byte-Sektoren.

| Bereich | Sektor | Byte-Offset | Inhalt |
|---|---|---|---|
| unbenutzt | 0–7 | 0 | bleibt unberührt (kein MBR/GPT-Konflikt) |
| Superblock, primär | 8–15 | 4 KiB | 4096 Byte |
| reserviert | 16–1023 | 8 KiB | für spätere Formatversionen |
| Superblock, Backup | 1024–1031 | 512 KiB | 4096 Byte, identisch bis auf `copy` |
| reserviert | 1032–2047 | | |
| Daten | ab 2048 | 1 MiB | `member_data_sectors`, Vielfaches der Chunk-Größe |

Achtung: Der md-Superblock Version 1.2 liegt ebenfalls bei 4 KiB. Ein
Mitglied kann nicht gleichzeitig md- und OpenRevo-Mitglied sein; die
Initialisierung über einem md-Superblock verlangt eine eigene Bestätigung.

Der Rest hinter dem Datenbereich (weniger als ein Chunk) bleibt ungenutzt.

## Superblock (little endian, 4096 Byte)

| Offset | Größe | Feld | Bedeutung |
|---|---|---|---|
| 0 | 8 | `magic` | ASCII `OPENREVO` |
| 8 | 4 | `version` | 1 |
| 12 | 4 | `sb_size` | 4096 |
| 16 | 16 | `array_uuid` | zufällig, gleich auf allen Mitgliedern |
| 32 | 16 | `member_uuid` | zufällig, eindeutig pro Mitglied |
| 48 | 4 | `nr_members` | 2–8 |
| 52 | 4 | `member_index` | Position im Stripe, 0 … `nr_members`−1 |
| 56 | 4 | `chunk_sectors` | Zweierpotenz, 8 … 8192 (4 KiB … 4 MiB) |
| 60 | 4 | `copy` | 0 = primär, 1 = Backup |
| 64 | 8 | `data_offset` | 2048; ≥ 1032 und 1-MiB-ausgerichtet |
| 72 | 8 | `member_data_sectors` | nutzbare Sektoren pro Mitglied |
| 80 | 8 | `array_sectors` | `nr_members × member_data_sectors` |
| 88 | 8 | `generation` | ≥ 1; in v1 immer 1 |
| 96 | 8 | `member_dev_sectors` | Gerätegröße bei der Initialisierung |
| 104 | 3988 | reserviert | 0 |
| 4092 | 4 | `csum` | CRC-32C (Castagnoli, Startwert ~0, Endinversion) über Byte 0–4091 |

**Erkennbarkeit für andere Werkzeuge:** Magic `OPENREVO` an Byte-Offset 4096
(und 524288). Bis ein libblkid-Patch existiert, zeigen `blkid`/`wipefs` die
Mitglieder als leer an – bekannte Einschränkung. `tools/revo-inventory
--signatures` prüft die Magic.

## Abbildung

Für `N` Mitglieder, Chunk `C = 2^s`, logischen Sektor `L`:

```text
chunk_index   = L >> s
member        = chunk_index % N            (N Zweierpotenz: chunk_index & (N-1))
member_sector = ((chunk_index / N) << s) + (L & (C-1))
Gerätesektor  = data_offset + member_sector
```

Identisch zu `dm-striped` mit `N`, `C` und Offset 2048 je Gerät – das ist die
Referenz der Tests und zugleich der Notzugang ohne Modul (siehe BETRIEB.md).

## Validierung

Pro Mitglied werden beide Kopien gelesen:

- beide gültig und gleich → verwendet;
- genau eine gültig → verwendet, Warnung („degraded“);
- keine Magic an beiden Stellen → Mitglied ist leer;
- alles andere (Prüfsumme, unbekannte Version, unplausible Felder, zwei
  gültige, aber verschiedene Kopien, Gerät kleiner als das Layout) → nicht
  vertrauenswürdig.

Ein Array wird nur aktiviert, wenn **alle** gefundenen Mitglieder gültig sind
und zusammenpassen: gleiche `array_uuid`, Geometrie und `generation`,
`nr_members` = Anzahl gefundener Mitglieder, jeder Index genau einmal, jede
`member_uuid` genau einmal (erkennt geklonte Platten). Die Reihenfolge kommt
dann ausschließlich aus `member_index`, nicht aus Port oder Gerätename.

Sind alle Mitglieder leer, ist die Karte `VALIDATED` (initialisierbar). Jede
Mischung führt zu `LOCKED`.
