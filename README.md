# OpenRevo

Ein logisches Laufwerk pro OCZ-RevoDrive-PCIe-Karte (`/dev/revo0`, …):
eigenständiges Linux-Kernelmodul, das die SSD-Mitglieder der Karte im Kernel
zu einem Stripe-Set zusammenfasst. Die Hardware bedient weiterhin der
unveränderte Stock-Treiber `mvsas`.

**Stand: 0.6, Entwicklungsversion.** Virtuell getestet auf fünf Kerneln, auf
der echten Karte bisher nur geladen und gescannt (kein Schreibzugriff). Nicht für
produktive Daten. Plan und Begründungen: [OCZ_PLAN.md](OCZ_PLAN.md).

## Was es gibt

| Bereich | Inhalt |
|---|---|
| `driver/` | Kernelmodul `openrevo.ko` (GPL-2.0), Compat-Schicht mit Compile-Probes |
| `tools/revo-inventory` | nur lesendes Inventar mit dynamischer PCI-Zuordnung |
| `tools/revoctl` | Scan, Status, Initialisierung, rw/ro, Freigabe |
| `tools/revo-baseline` | Phase-0-Messung, ausschließlich lesend |
| `tools/revo-verify-read` | lesender Abgleich von `/dev/revoN` mit den Mitgliedern |
| `tests/unit/` | Layout-Bibliothek als Userspace-Programm (ASan/UBSan), dieselbe Datei läuft als KUnit |
| `tests/tools/` | Tests des Inventarwerkzeugs gegen simulierte sysfs-Bäume |
| `tests/virtual/` | Modultests auf Loop-, device-mapper- und scsi_debug-Geräten |
| `ci/` | Kernel-Matrix in User Mode Linux (ohne root), GitHub-Workflow |
| `docs/` | [Betrieb](docs/BETRIEB.md), [Layout](docs/LAYOUT.md), [API-Spike](docs/API-SPIKE.md), [Phase 0](docs/PHASE0.md), [Tests](docs/TESTS.md), [Protokoll](docs/PROTOKOLL.md) |
| `CHANGELOG.md` | [Änderungen je Version](CHANGELOG.md) |
| `packaging/` | [Installation](packaging/README.md): DKMS, systemd-Unit, optionale udev-Regeln |

## Stand der Phasen aus dem Plan

| Phase | Stand |
|---|---|
| 0 Inventar/Baseline | Inventar, Signaturen und erster Baseline-Lauf erledigt (altes md-Array auf den Mitgliedern gefunden); SMART und Engpassanalyse offen |
| 1 Skelett, Layout, Spike Variante B | erledigt |
| 2 Compat, Symbol-Liste, CI-Matrix | erledigt für GCC; Clang und sparse nicht gelaufen (nicht installiert) |
| 3 Discovery, Claim, Metadaten, Zustände | erledigt; PCI-Pfad auf der echten Karte ausgeführt (Scan, `VALIDATED`) |
| 4 Initialisierung, Schreibpfad, Flush/FUA, Fehlerpfade | virtuell erledigt (ohne fio: eigener Verifizierer) |
| 5 Hardware | initialisiert (512-KiB-Chunks), fio-Verify lesend und schreibend, ext4 über Modul-Neuladen geprüft; Neustart geprüft; **Suspend geht mit dieser Karte nicht** (mvsas, siehe BETRIEB.md); offen: Fehlerpfade, Dauerlast |
| 6 DKMS, Signierung | Installationsskript, DKMS-Konfiguration und systemd-Unit vorhanden; auf dem Zielsystem installiert, Neustart mit automatischem Einhängen geprüft; Kernel-Update und Secure Boot offen |
| 7 Freigabe 1.0 | offen |

## Schnellstart

```bash
python3 tools/revo-inventory            # was hängt an der Karte? (ohne root)
make -C tests/unit check                # Layout-Tests
python3 -m unittest discover -s tests/tools
make -C driver                          # Modul gegen den laufenden Kernel
```

Modultests ohne root und ohne echte Datenträger (baut einen
User-Mode-Linux-Kernel mit KASAN und lockdep, braucht `flex` und `bison`):

```bash
sh ci/matrix.sh                         # 6.12, 6.18, 7.0, 7.3 und Mainline
sh ci/uml.sh ~/.cache/openrevo/src/linux-7.0.14 all
```

Betrieb auf der Karte: [docs/BETRIEB.md](docs/BETRIEB.md). Vorher
[docs/PHASE0.md](docs/PHASE0.md) lesen – Backups zuerst.

## Sicherheitsregeln (Kurzfassung von Abschnitt 9 des Plans)

- Modul laden ändert nichts; nichts geschieht automatisch.
- Kein `wipefs`, `mkfs`, Firmware-Update, Secure Erase oder PCI-Unbind durch
  dieses Projekt. mvsas wird nie geblacklistet.
- Schreibtests zuerst nur virtuell; auf der Karte erst nach Images aller
  Mitglieder und ausdrücklicher Freigabe.
- Das NVMe-Systemlaufwerk wird von keinem Werkzeug angefasst.

## Lizenz

GPL-2.0, siehe [LICENSES/GPL-2.0](LICENSES/GPL-2.0). Aus `raid0.c` oder
`dm-stripe.c` wurde kein Code übernommen; beide dienten als Lesereferenz,
`dm-striped` zusätzlich als Vergleichsimplementierung in den Tests.
