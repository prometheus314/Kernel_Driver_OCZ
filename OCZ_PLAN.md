# OCZ_PLAN.md – OpenRevo

**Status:** Entwicklungsplan, kein fertiger Treiber · **Stand:** 24.11.2026 · **Revision:** 2  
**Entwicklungsbasis:** Linux 7.0, Kubuntu 26.04 / 7.0.0-44-generic  
**Unterstützte Kernel:** ab 6.12 LTS; Pflichttests auf 6.12, 6.18, 7.0 und der nächsten LTS-Version (voraussichtlich 7.3)  
**Sprache:** C (Kernel-C nach upstream-Konventionen) · **Lizenz:** GPL-2.0

### Änderungen gegenüber Revision 1

- Kein mvsas-Fork mehr. OpenRevo ist ein eigenständiges Modul auf der Block-Schicht; die Hardware bleibt beim unveränderten Stock-mvsas.
- Frontend ist bio-basiert (`submit_bio`), nicht blk-mq.
- Hot Path nach dem Vorbild von `raid0.c`: der Block-Layer splittet, das Modul schreibt nur Ziel und Sektor um.
- 1.0-Ziel: Mitglieder exklusiv beansprucht, aber sichtbar. Vollständiges Verstecken ist eine optionale Erweiterung nach 1.0.
- Kernel-Fenster konkret festgelegt, Compat-Strategie und CI-Matrix ergänzt.
- Baseline-Messung als Phase 0 vor jeder Implementierung.
- DISCARD/TRIM aus 1.0 herausgenommen.
- Nicht-Ziele, blkid-Erkennbarkeit der Metadaten und Testtopologie mit `scsi_debug` ergänzt.

Alle Aussagen zu Kernel-APIs in diesem Plan sind Arbeitsannahmen und werden im API-Spike (Phase 1/2) gegen die Quellen der Pflicht-Kernel geprüft.

## 1. Auftrag und Zielbild

Den ursprünglichen OCZ-RevoDrive-Treiber funktional nachbauen: pro unterstützter PCIe-Karte genau ein nutzbares logisches Laufwerk (`/dev/revo0`, `/dev/revo1`, …), das die Daten im Kernel über die SSD-Mitglieder verteilt. Kein permanenter Userspace-I/O-Dienst, kein VFIO, keine proprietären Binärmodule.

Die Hardwareansteuerung wird nicht neu erfunden und nicht geforkt. Der Stock-Treiber `mvsas` bedient die Karte unverändert; OpenRevo setzt als eigenständiges Modul auf den von ihm bereitgestellten Blockgeräten auf.

**Mehrwert gegenüber md-raid0 plus udev-Regel:** automatische Zuordnung der Mitglieder über die PCI-Topologie, fester Gerätename pro Karte, race-freier exklusiver Claim der Mitglieder und ein gesperrtes Aggregat bei unvollständiger oder mehrdeutiger Topologie. Ein Geschwindigkeitsvorteil gegenüber md-raid0 ist nicht das Ziel und nicht zu erwarten; Ziel ist Gleichstand.

**Qualitätsziele:** maximale Durchsatzrate heißt, dem Pfad unterhalb des Moduls nichts hinzuzufügen (keine Allokation, kein Lock, kein eigener Thread im Normalfall). Stabilität heißt, Fehlerbehandlung und Reset in SCSI-EH und libata zu belassen und möglichst wenig eigenen Zustand zu führen.

**Sichtbarkeit der Mitglieder:** In Version 1.0 bleiben die Mitglieder als `sd`-Geräte sichtbar, sind aber durch den Kernel-Claim gegen Mounten und fremde exklusive Öffnung gesperrt. Vollständiges Verstecken ist optional (Abschnitt 3, Variante B).

**Nicht-Ziele für 1.0:**

- Booten von `/dev/revoN` und initramfs-Integration.
- DISCARD/TRIM, WRITE ZEROES.
- Redundanz, degradierter Betrieb, Rebuild.
- Binärkompatibilität mit dem originalen OCZ-VCA-Layout.

**Abgrenzung:** Funktionale Nachbildung ist nicht gleich binärkompatible VCA-2.0-Nachbildung. Das originale OCZ-Datenlayout und proprietäre Kommandos sind unbekannt. Ohne belastbare Dokumentation oder Referenzmessungen keine Behauptung originaler VCA-Kompatibilität. Alte Daten dürfen niemals automatisch als neues Layout interpretiert werden.

## 2. Referenzhardware und gesicherte Befunde

| Eigenschaft | Befund |
|---|---|
| PCI-ID / Subsystem | 1b85:1041 / 1b85:1041 |
| Revision | 02 |
| Controllerfamilie | `chip_9485` laut mvsas-PCI-Tabelle |
| PCI-Adresse (nur Testsystem) | 0000:06:00.0 |
| PCIe-Link | 5 GT/s, x4 aktuell; x8 laut Controllerfähigkeit |
| BAR0 / BAR2 | 128 KiB / 256 KiB |
| Reset | FLR nicht unterstützt; alternative Methoden noch offen |
| IOMMU-Gruppe | 13; Isolation nicht geprüft |
| Treiber | mvsas 0.8.16 |
| Erkannte Mitglieder | vier ATA-Geräte, SCSI 6:0:0:0 bis 6:0:3:0 |
| Modell / Firmware | OCZ-REVODRIVE3 X2 / 2.25 |
| Gemeldete Kapazität | je 111,8 GiB; Summe ca. 447,2 GiB |
| Systemlaufwerk | Samsung 970 EVO Plus 1 TB (`nvme0n1`); strikt unberührt lassen |

**Kapazitätswiderspruch:** Die PCI-Namensdatenbank nennt 240 GB, die vier gemeldeten Kapazitäten ergeben ungefähr 480 GB. Wahrscheinliche Erklärung: Die PCI-ID wird über mehrere Kapazitätsvarianten geteilt und der Datenbankname stammt von einem 240-GB-Modell. Das ist eine Vermutung. Die echte Kapazität, eindeutige Identität und Unabhängigkeit der Mitglieder müssen vor Schreibfreigabe verifiziert werden. Keine Kapazität aus PCI-ID oder Modellname ableiten.

**Leistungsgrenze:** PCIe 2.0 x4 liefert maximal 2 GB/s je Richtung vor Protokolloverhead. Weitere Engpässe unterhalb des Moduls: mvsas (Interrupt- und Queue-Modell), NCQ-Tiefe pro Mitglied, SandForce-Controller. Wo der tatsächliche Engpass liegt, klärt Phase 0.

## 3. Architekturentscheidung

```mermaid
flowchart TD
    A[Dateisystem / Anwendungen] --> B[revo gendisk, bio-basiert]
    B --> C[Remap: Mitglied und Sektor umschreiben]
    C --> D[sd-Blockgeräte der Mitglieder, exklusiv beansprucht]
    D --> E[SCSI / libsas / libata / Stock-mvsas]
    E --> F[Marvell 9485 / OCZ PCIe-Karte]
    F --> G[SSD-Mitglieder]
```

**Grundsatzentscheidungen:**

- **Kein mvsas-Fork.** Ein Fork hinge an libsas-Interna, die sich zwischen Kernel-Versionen häufig ändern, und widerspräche dem Ziel der Versionsportabilität. OpenRevo nutzt ausschließlich exportierte Block-Layer-Schnittstellen.
- **Bio-basiertes Frontend.** Ein Stacking-Treiber implementiert `submit_bio` in den `block_device_operations`, wie md und dm. Ein blk-mq-Frontend würde Request-Klone erfordern und bringt hier keinen Gewinn.
- **Fehlerbehandlung bleibt unten.** Timeouts, Resets und Retries erledigen SCSI-EH und libata. OpenRevo reicht Fehler nach oben durch und stoppt das Array.

**Variante A – Ziel für 1.0:** Eigenständiges Modul auf den vorhandenen `sd`-Blockgeräten. Mitglieder werden mit Holder exklusiv geöffnet. Sie bleiben sichtbar; root kann sie über nicht-exklusive Öffnung weiterhin lesen und schreiben. UDisks-/udev-Regeln sind nur UI-Schutz.

**Variante B – optionale Erweiterung nach 1.0:** Mitglieder ohne öffentliche `sd`-Geräte. Kandidat ist der Mechanismus `no_uld_attach` am SCSI-Gerät, mit dem RAID-HBAs ihre Mitgliedsplatten vor `sd` verbergen. Kosten:

- Der Hook sitzt im Host-Template von mvsas, also ist ein kleiner mvsas-Patch nötig. Das führt den Wartungsaufwand eines Forks in kleinem Umfang wieder ein.
- Ohne `sd` müssen READ/WRITE, SYNCHRONIZE CACHE und weitere Kommandos als Passthrough-Requests selbst gebaut werden.
- Stock-mvsas und die gepatchte Fassung dürfen nicht gleichzeitig dieselbe PCI-Funktion kontrollieren.

**Entscheidungstor (früh, in Phase 1):** Ein kurzer Spike prüft, ob Variante B mit einem kleinen, isolierten Patch machbar ist. Das Ergebnis wird dokumentiert; es ändert das 1.0-Ziel nicht. Keine direkte Einspeisung privater SAS-Tasks unter Umgehung von libsas/libata, keine Hacks an `sd`, keine gefälschten SCSI-Antworten.

## 4. Quellcodebasis und Referenzen

| Quelle | Verwendung |
|---|---|
| `drivers/md/raid0.c` | Vorbild für Remap-Pfad, Limits, Flush-Behandlung |
| `drivers/md/dm-stripe.c` | Referenz für Mapping; Vergleichsimplementierung in Tests |
| `block/`, `include/linux/blkdev.h`, `include/linux/bio.h` | gendisk, Queue-Limits, BIO-Lebenszyklus |
| `drivers/scsi/mvsas/` | nur Lesereferenz: PCI-ID-Tabelle, Host-Template, Topologie |
| `drivers/scsi/libsas/`, `drivers/ata/` | nur Lesereferenz: Transport, Discovery, Fehlerbehandlung |

Primärquellen:
- [RAID0](https://github.com/torvalds/linux/blob/v7.0/drivers/md/raid0.c)
- [Device Mapper Striping](https://github.com/torvalds/linux/blob/v7.0/drivers/md/dm-stripe.c)
- [Striped-Target-Dokumentation](https://docs.kernel.org/admin-guide/device-mapper/striped.html)
- [mvsas (Linux v7.0)](https://github.com/torvalds/linux/tree/v7.0/drivers/scsi/mvsas)
- [Historischer OCZ-Support-Patch](https://lkml.rescloud.iu.edu/hypermail/linux/kernel/1110.1/00166.html)
- [Commit zur PCI-ID-Unterstützung](https://git.zx2c4.com/linux-dev/commit/?id=99a700bcc75429ba84a672d04f0b650dcc5b3042)
- [Externe Kernelmodule](https://docs.kernel.org/kbuild/modules.html)
- [Kernel-Lizenzregeln](https://docs.kernel.org/process/license-rules.html)
- [Kernel-Releases und LTS-Laufzeiten](https://www.kernel.org/category/releases.html)

Den exakten Ubuntu-Quellstand zur installierten ABI zusätzlich beschaffen und Commit/Tag, Konfiguration und Paketversion im Repository fixieren. `v7.0` ist eine Referenz, nicht automatisch identisch mit Ubuntu 7.0.0-44. Wird Code aus `raid0.c` oder `dm-stripe.c` übernommen, Copyright- und SPDX-Hinweise erhalten und Änderungen nachvollziehbar dokumentieren.

## 5. Repository-Struktur (Entwurf)

```text
openrevo/
  OCZ_PLAN.md
  README.md
  LICENSES/
  driver/
    Kbuild
    Makefile
    revo_core.c             # Kartenobjekt, Zustandsmaschine, percpu_ref
    revo_discovery.c        # Topologie-Schnittstelle, PCI-/Mitgliedserkennung
    revo_layout.c           # Mapping und Metadatenvalidierung (KUnit-testbar)
    revo_io.c               # submit_bio, Remap, Flush-Fan-out
    revo_block.c            # gendisk, Queue-Limits
    revo_recovery.c         # Mitgliedsausfall, Quiesce, Remove
    revo_sysfs.c            # Status und Diagnose
    revo.h
    compat/                 # Compile-Probes und Wrapper pro API-Bruch
  tools/                    # Inventar, explizite Initialisierung
  tests/                    # KUnit, null_blk/Loop, scsi_debug-Topologie, fio
  ci/                       # Kernel-Matrix, Sanitizer-Konfigurationen
  docs/                     # Layout, Symbol-Liste, Wiederherstellung, Messprotokolle
  packaging/                # DKMS, Modulsignierung, udev optional
  patches/                  # nur für Variante B: mvsas-Patch, optional
```

Dateinamen sind Entwurf, keine Aussage über bereits implementierte Funktionen.

## 6. Generische Erkennung und Lebenszyklus

- Whitelist aus bestätigten OCZ-PCI-IDs; initial ausschließlich `1b85:1041`. Weitere IDs aus mvsas sind Kandidaten, keine automatisch freigegebenen Modelle.
- Mitglieder ausschließlich über PCI-Elternschaft und stabile Transporttopologie zuordnen; keine `/dev/sdX`-, Hostnummer-, BAR- oder Kapazitätskonstanten.
- **Discovery hinter einer Schnittstelle kapseln.** Die Topologieabfrage (welches Blockgerät gehört zu welcher Karte, an welchem Port) ist eine austauschbare Schicht, damit Tests sie mit `scsi_debug`-Hosts oder einer Testimplementierung ersetzen können.
- Seriennummer/WWN (falls vorhanden), Port/PHY, Sektorgrößen, Kapazität und Firmware erfassen; fehlende oder doppelte Identitäten erkennen.
- **Mitgliedsreihenfolge:** bei der Erstinitialisierung deterministisch aus der PHY-/Port-Nummer, danach ausschließlich aus validierten Metadaten.
- Mehrere Karten getrennt verwalten. Keine Vermischung von Mitgliedern. Unvollständige oder mehrdeutige Topologie führt zu gesperrtem Aggregat.
- Asynchrone Discovery abwarten; kein fester Sleep als Abschlusskriterium. Scan-, Hotplug- und Remove-Races testen.
- Zustände: DISCOVERING → VALIDATED → READ_ONLY → ACTIVE; Fehler führen zu FAILED/QUIESCING → REMOVED. Schreibmodus nur nach expliziter Initialisierung oder validiertem eigenem Layout.
- **Lebenszyklus über `percpu_ref`:** Jeder I/O hält eine Referenz; Quiesce und Remove sperren neue I/Os, warten auf die letzte Completion und geben erst dann Ressourcen frei. Kein Lock und kein gemeinsamer atomarer Zähler im I/O-Pfad.
- Gerätename `revoN`, Partitionen `revoNpM`, dynamisch zugewiesene Major-Nummer.

## 7. Datenlayout und RAID-0-Algorithmus

Initial gleich große nutzbare Mitgliedsbereiche; ungleiche Kapazitäten auf das kleinste Mitglied begrenzen, keine RAID-Zonen in Version 1. Alle Berechnungen in 64 Bit mit Overflow- und Alignment-Prüfung. Einheit in der Mapping-Funktion: Linux-Sektoren à 512 Byte; physische/logische Blockgröße zusätzlich beachten.

**Chunk-Größe nur als Zweierpotenz**, damit der Hot Path ohne Division auskommt. Für N Mitglieder, Chunk-Größe C = 2^s Sektoren, logischen Sektor L:

```text
chunk_index = L >> s
member      = chunk_index % N            # bei N = 4: chunk_index & 3
member_lba  = data_offset[member] + ((chunk_index / N) << s) + (L & (C - 1))
usable      = N * round_down(min(member_usable_sectors), C)
```

Für N als Zweierpotenz werden Modulo und Division ebenfalls durch Maske und Shift ersetzt; für andere N bleibt eine 64-Bit-Division pro BIO. Startwert 128 KiB pro Mitglied (256 Sektoren); bei vier Mitgliedern 512 KiB vollständiger Stripe. 64/128/256/512 KiB gegeneinander messen. Tests für erste/letzte Sektoren, Übergänge, große Werte, ungleiche Kapazitäten und Offsets.

**Eigenes Layout `OpenRevo v1`:** versionierte Metadaten mit Magic, Karten-/Array-UUID, Mitglieds-ID und Index, Anzahl, Chunk-Größe, Datenoffset, nutzbare Größe, Generation und Prüfsumme. Reservierte ausgerichtete Bereiche und redundante Kopien vor Festlegung des Formats spezifizieren. Datenoffset auf 1 MiB ausrichten.

**Erkennbarkeit für andere Werkzeuge:** Magic an einem festen, dokumentierten Offset, sodass `blkid`/`wipefs` die Mitglieder als belegt erkennen können. Ohne das bieten Installer und Partitionierer die Mitglieder als leere Platten an. Ein libblkid-Patch ist für die Zeit nach der Formatfestlegung eingeplant; bis dahin als bekannte Einschränkung dokumentieren.

Kein Überschreiben historischer Metadaten. Aktivierung nur bei vollständigem, konsistentem Satz. Layoutänderungen nicht implizit durchführen. Keine Redundanz: Ausfall eines Mitglieds gefährdet das gesamte Array.

## 8. I/O, Konsistenz und Fehlerbehandlung

**Hot Path (READ/WRITE):**

- `chunk_sectors` in den Queue-Limits auf die Chunk-Größe setzen. Der Block-Layer splittet dann an Chunk-Grenzen; jedes ankommende BIO trifft genau ein Mitglied.
- Remap in place: Zielgerät und Sektor im BIO umschreiben und weiterreichen. Kein Klon, kein Eltern-Tracking, keine eigene Completion, keine Allokation.
- Kein Workqueue, kein eigener Thread; die Completion läuft im Kontext des unteren Geräts.
- `REQ_NOWAIT` durchreichen, sofern alle Mitglieder es unterstützen.
- Ein defensiver Split-Pfad für BIOs, die trotz Limits eine Chunk-Grenze überschreiten, bleibt als Rückfall mit eigenem `bio_set` erhalten und wird getestet.

**Queue-Limits:** über die Stacking-Helfer des Kernels aus den Mitgliedern ableiten, nicht von Hand. `io_min` = Chunk-Größe, `io_opt` = Stripe-Breite. Read-ahead nur auf dem Aggregat einstellen.

**FLUSH/PREFLUSH/FUA:**

- Leeres Flush-BIO: an alle Mitglieder verteilen (ein Klon pro Mitglied aus einem `bio_set`, verkettet), Abschluss erst nach allen Antworten. Dies ist der einzige reguläre Pfad mit Allokation.
- Schreib-BIO mit PREFLUSH: zuerst alle Mitglieder flushen, dann die Daten ohne PREFLUSH an das Zielmitglied.
- FUA: mit dem Daten-BIO an das Zielmitglied durchreichen; FUA auf dem Aggregat nur anbieten, wenn das untere Gerät es real oder per korrekter Emulation leistet.
- Keine erfolgreiche Completion vor erforderlicher Persistenz.

**DISCARD/TRIM und WRITE ZEROES:** nicht in 1.0. Das Aggregat meldet keine Discard-Unterstützung. Begründung: Discard über Stripe-Grenzen erfordert eine eigene Bereichsberechnung pro Mitglied, und TRIM auf SandForce hinter libsas/SAT ist ungeprüft. Spätere Aufnahme nur bei nachgewiesener Unterstützung aller Mitglieder.

**Fehler:**

- Keine eigenen Retries. Fehler eines Mitglieds an die Blockschicht melden.
- Bei Mitgliedsausfall oder -entfernung das Aggregat als tot markieren (`blk_mark_disk_dead()` oder Äquivalent der jeweiligen Kernel-Version), neue I/Os ablehnen, Zustand FAILED. Kein degradiertes RAID0, kein automatischer Rebuild.
- Suspend/Resume, Shutdown, Modul-Remove und Controllerreset erst nach bestandenen Tests freigeben. Kein blindes Bus-Reset.

**Tuning der Mitglieder (Userspace, dokumentiert, nicht im Modul erzwungen):** I/O-Scheduler `none`, `nr_requests`, IRQ-Affinität von mvsas. Jede Einstellung nur mit Messung aus Phase 0/5 übernehmen.

**SMART/Health:** pro Mitglied über die vorhandenen Geräte; Arraystatus darf Mitgliedsfehler nicht verschleiern. Keine erfundenen aggregierten SMART-Werte.

## 9. Sicherheitsregeln für alle Implementierungsschritte

- Standardmodus: nur Diagnose, keine Änderungen an Datenträgern. Read-only-Prototyp muss Schreib- und andere mutierende Requests ablehnen.
- Kein automatisches `wipefs`, `mkfs`, RAID-Create, Firmware-Update, Secure Erase oder PCI-Unbind.
- Vor Hardwaretests Backup/Images aller Mitglieder auf separatem Medium erstellen; vorhandene Signaturen protokollieren. Images erst bei verifizierter Zuordnung lesen. Alte VCA-Daten nicht ohne bestätigtes Layout importieren.
- Schreibtests zunächst ausschließlich auf virtuellen Testdisks. Auf echter Karte nur nach ausdrücklicher Freigabe und bestätigter Geräteidentität; keine Tests auf dem NVMe-Systemlaufwerk.
- Exklusivität der unteren Geräte und fehlende Mounts, Swap, Holder und bestehende RAID-/LVM-Nutzung vor Aktivierung prüfen. Race-freie Claims im Kernel statt bloßer Vorabprüfung.
- Baseline-Messungen auf der Karte nur über read-only angelegte Mappings (Abschnitt 13); kein `mdadm --create` auf den echten Mitgliedern.
- mvsas niemals global blacklisten. Nur für Variante B gilt zusätzlich: Stock-mvsas und die gepatchte Fassung nicht gleichzeitig an derselben PCI-Funktion.

## 10. Phasen und Abnahmekriterien

| Phase | Version | Arbeitspaket | Abnahme |
|---|---|---|---|
| 0 | – | Inventar; Baseline lesend auf der Karte (Einzelmitglieder parallel, dm-striped read-only); `perf`, `blktrace` | Mitglieder eindeutig erkannt; Zahlen und Engpass dokumentiert; keine Schreibzugriffe |
| 1 | 0.1 | Skelett auf `null_blk`/Loop: bio-basiertes gendisk, Remap-Pfad, read-only; Layout-Bibliothek mit KUnit; Spike zu Variante B | bytegenau gegen dm-striped; Writes abgelehnt; Spike-Ergebnis dokumentiert |
| 2 | 0.2 | Compat-Schicht, Symbol-Liste, CI-Matrix (6.12, 6.18, 7.0, Mainline-rc) mit Sanitizern | baut und besteht Tests auf allen Pflicht-Kerneln |
| 3 | 0.3 | Discovery über PCI-Topologie, exklusiver Claim, Metadaten v1, Zustandsmaschine | zwei simulierte Karten getrennt; fehlende/doppelte Mitglieder erkannt; gesperrtes Aggregat bei Mehrdeutigkeit |
| 4 | 0.5 | Explizite Initialisierung, Schreibpfad, Flush/FUA, Remove- und Fehlerpfade | fio-Verify und Persistenztests virtuell bestanden; Fault-Injection ohne UAF/Hänger; keine stillen Fehler |
| 5 | 0.7 | Hardware: erst lesend, dann freigegebene Schreibtests; Chunk-Größen und Tuning messen | verifizierte Kapazität; fio-Verify fehlerfrei; Durchsatz innerhalb weniger Prozent von md-raid0 |
| 6 | 0.9 | DKMS, Signierung, Dokumentation; nächste LTS-Version in die Pflichtmatrix | Install/Upgrade/Uninstall und Recovery reproduzierbar |
| 7 | 1.0 | Freigabe für bestätigte Modelle | alle Pflichtprüfungen bestanden; bekannte Einschränkungen dokumentiert |

Optionale Arbeitspakete nach 1.0, jeweils eigenständig:

- **Variante B:** Mitglieder ohne öffentliche `sd`-Geräte, sofern der Spike aus Phase 1 einen tragfähigen Weg gezeigt hat.
- **DISCARD/TRIM.**
- **VCA-Kompatibilität (Forschung):** Originaltreiber legal beschaffen, Version/Lizenz/Hash dokumentieren, historisches Layout anhand von Images untersuchen, read-only Import separat validieren. Keine Abhängigkeit von proprietärem Code im Standardtreiber.

## 11. Build und Kernel-Kompatibilität

Kernelmodule haben keine stabile interne ABI. "Für alle neueren Kernel" bedeutet hier: quellcodeportabel innerhalb eines definierten Fensters und auf jeder Pflichtversion getestet, nicht eine einzige `.ko` für alle.

**Kernel-Fenster:**

| Rolle | Kernel | Begründung |
|---|---|---|
| Entwicklungsbasis | 7.0 (Ubuntu 7.0.0-44) | Zielsystem |
| Untergrenze | 6.12 LTS | älteste LTS-Version mit der aktuellen Block-API (Annahme, im Spike prüfen); laut kernel.org bis Dezember 2028 gepflegt |
| Pflichttest | 6.18 LTS | aktuellste LTS-Version; bis Dezember 2028 gepflegt |
| Pflichttest ab Erscheinen | nächste LTS-Version | voraussichtlich 7.3; noch nicht offiziell benannt |
| Frühwarnung | Mainline-rc | darf fehlschlagen; zeigt API-Brüche vor dem Release |

Kernel unterhalb 6.12 werden nicht unterstützt. Die Untergrenze wird angehoben, wenn eine LTS-Version ihr Wartungsende erreicht.

**Compat-Strategie:**

- Liste aller genutzten Kernel-Symbole in `docs/`; ausschließlich exportierte Symbole, so wenige wie möglich. Keine privaten Symbol-Hacks; fehlt ein Symbol, wird der Entwurf geändert.
- Compile-Probes pro API-Bruch statt `LINUX_VERSION_CODE`-Vergleichen, weil Distributionskernel Backports enthalten. Wrapper liegen in `compat/`, der übrige Code bleibt frei von Versionsverzweigungen.
- Bekannte Bruchstellen, die im Spike zu prüfen sind: Öffnen und Beanspruchen von Blockgeräten, `queue_limits`-API und Limit-Stacking, Anlegen des gendisk, Split-Helfer für BIOs.

**CI:** jeder Commit baut gegen alle Pflicht-Kernel mit GCC und Clang, `W=1`, sparse; Tests laufen mit KUnit sowie KASAN, lockdep und KCSAN.

Vorbereitende Befehle (installieren nur Entwicklungswerkzeuge, keine SSD-Änderung):

```bash
sudo apt install build-essential git linux-headers-$(uname -r) dkms sparse
apt-cache show linux-modules-$(uname -r) | grep -E '^(Source|Version):'
modinfo mvsas
```

Geplanter Build nach Erstellung von Kbuild:

```bash
make -C /lib/modules/$(uname -r)/build M="$PWD/driver" modules
```

DKMS erst nach erfolgreicher Basisvalidierung; bei Secure Boot Modul korrekt signieren, Secure Boot nicht pauschal abschalten. Keine automatische Aktivierung eines Aggregats durch die Installation.

## 12. Test- und Benchmarkplan

1. **Unit-Tests** für Mapping, Metadaten, Überläufe und Zustandsübergänge (KUnit).
2. **Virtuelle Blockgeräte** (`null_blk`, Loop-Images) für Größen, Chunk-Grenzen, Split-Rückfallpfad, fehlerhafte und fehlende Mitglieder; `dm-flakey`/Fault-Injection für Teilfehler.
3. **Topologie:** mehrere `scsi_debug`-Hosts simulieren zwei Karten, fehlende und doppelte Mitglieder. QEMU emuliert den Marvell 9485 nicht; virtuelle Tests prüfen die Aggregation und Discovery-Logik, nicht die Hardware.
4. **Referenzvergleich** mit dm-striped und md-raid0 bei gleichem Chunk und gleichen Datenoffsets: bytegenaue Übereinstimmung auf Testimages, Durchsatzvergleich auf der Hardware.
5. **Hardware:** zuerst lesend, dann freigegebene Schreibtests mit `fio` und Datenverifikation. Queue-Tiefen, Blockgröße, CPU-Auslastung, p50/p99-Latenz, Fehler und Temperatur protokollieren. Komprimierbare und schlecht komprimierbare Daten getrennt messen (SandForce).
6. **Persistenz** nach kontrolliertem Neustart, Flush/FUA, Fehler- und Wiederanlaufverhalten. Power-loss-Tests nur auf entbehrlicher Hardware.

Beispiel für einen ausschließlich lesenden Benchmark auf einem später vorhandenen, validierten Aggregat:

```bash
sudo fio --name=revo-read --filename=/dev/revo0 --readonly \
  --rw=read --direct=1 --ioengine=libaio --bs=1M --iodepth=16 \
  --time_based=1 --runtime=30 --group_reporting
```

**Akzeptanz:** null Datenintegritätsfehler im gesamten Pflicht-Testset, keine neuen Kernel-Warnungen oder Hänger, keine unerwarteten Schreibzugriffe. Leistungsziel ist Gleichstand mit md-raid0 innerhalb weniger Prozent; die konkrete Schwelle wird anhand der Baseline aus Phase 0 festgelegt. Kein versprochener Vorteil gegenüber NVMe oder Standard-RAID.

## 13. Nächster konkreter Arbeitsschritt – Phase 0, nur lesend

**Inventar** auf dem vorhandenen Kubuntu-System:

```bash
uname -r
lspci -nnk -d 1b85:
lsblk -d -b -o NAME,SIZE,MODEL,SERIAL,WWN,REV,HCTL,LOG-SEC,PHY-SEC
lsblk -o NAME,TYPE,SIZE,MOUNTPOINTS
lsblk -D
for p in /sys/class/block/sd*; do
    [ -e "$p/device" ] || continue
    printf '%s %s\n' "${p##*/}" "$(readlink -f "$p/device")"
done
ls -l /dev/disk/by-path/ | grep '06:00.0'
cat /sys/bus/pci/devices/0000:06:00.0/reset_method 2>/dev/null || true
```

Für jedes über die PCI-Elternschaft eindeutig als Revo-Mitglied identifizierte Gerät zusätzlich `sudo wipefs -n /dev/<mitglied>` und `sudo smartctl -x /dev/<mitglied>` ausführen (smartmontools ggf. installieren; ATA-Passthrough kann eingeschränkt sein). Keine pauschale Schleife über alle Festplatten. Seriennummern bei öffentlicher Weitergabe schwärzen, dabei eindeutige Zuordnung erhalten.

**Baseline**, erst nach eindeutiger Zuordnung der vier Mitglieder (hier `<m0>` bis `<m3>`):

1. Obergrenze ohne Aggregation: alle vier Mitglieder gleichzeitig lesen.

```bash
sudo fio --readonly --rw=read --direct=1 --ioengine=libaio --bs=1M \
  --iodepth=16 --time_based=1 --runtime=30 --group_reporting \
  --name=m0 --filename=/dev/<m0> --name=m1 --filename=/dev/<m1> \
  --name=m2 --filename=/dev/<m2> --name=m3 --filename=/dev/<m3>
```

2. Referenz mit Striping: dm-striped als read-only Mapping. `<laenge>` = 4 × (Mitgliedssektoren abgerundet auf ein Vielfaches von 256).

```bash
sudo dmsetup create revo-ref --readonly --table \
  "0 <laenge> striped 4 256 /dev/<m0> 0 /dev/<m1> 0 /dev/<m2> 0 /dev/<m3> 0"
sudo fio --name=ref-read --filename=/dev/mapper/revo-ref --readonly \
  --rw=read --direct=1 --ioengine=libaio --bs=1M --iodepth=16 \
  --time_based=1 --runtime=30 --group_reporting
sudo dmsetup remove revo-ref
```

Das Mapping schreibt nichts auf die Mitglieder. Die gelesenen Daten sind inhaltlich bedeutungslos, weil das alte Layout unbekannt ist; gemessen wird nur der Durchsatz. Den Befehl vor der Ausführung gegen die Gerätezuordnung prüfen.

3. Beide Läufe mit `perf` und `blktrace` begleiten, um den Engpass zu lokalisieren (Link, mvsas, NCQ, SSD).

**Definition of Done für Phase 0 und den ersten Coding-Schritt:** Inventar und Baseline dokumentiert; reproduzierbarer Quellen-Checkout der Pflicht-Kernel; nicht destruktives Inventarwerkzeug mit dynamischer PCI-Zuordnung; Tests für zwei Karten, fehlende Mitglieder und den Kapazitätswiderspruch. Erst dann das Skelett aus Phase 1 beginnen.

## 14. Offene Risiken und getroffene Annahmen

- Alle Aussagen zu konkreten Kernel-APIs und deren Einführungsversionen sind ungeprüfte Arbeitsannahmen bis zum Spike; das betrifft auch die Untergrenze 6.12.
- Die nächste LTS-Version ist noch nicht offiziell benannt; 7.3 ist eine Erwartung.
- In Variante A bleiben die Mitglieder für root erreichbar; der Claim schützt nicht gegen nicht-exklusive Schreibzugriffe.
- Variante B ist ungeprüft und erfordert voraussichtlich einen mvsas-Patch.
- Der Engpass liegt vermutlich unterhalb des Moduls; reale Performance, IRQ-Verhalten von mvsas und NCQ-Tiefe sind nicht gemessen.
- Gemeldete Kapazität ≠ gesicherte physische Kapazität; Seriennummern, Portidentität und Metadaten noch nicht geprüft. Die Erklärung des Kapazitätswiderspruchs ist eine Vermutung.
- Ohne libblkid-Unterstützung erkennen fremde Werkzeuge die Mitglieder nicht als belegt.
- Originale VCA-Spezifikation und Quellcode nicht verfügbar bzw. nicht nachgewiesen.
- Externer Modulbuild, Secure Boot, Reset-Verhalten und Suspend/Resume sind ungeprüft.
- Architektur, eigener Metadatenstandard und 128-KiB-Startwert sind Planungsentscheidungen, keine Eigenschaften der Originalsoftware.
- Dieser Plan enthält keine fertige Treiberimplementierung und wurde nicht auf der Zielhardware ausgeführt.
