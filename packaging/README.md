# Feste Installation: DKMS, Werkzeuge, systemd

Stand 25.11.2026: Dateien geschrieben; der DKMS-Bau ist ohne root gegen
Ubuntu 7.0.0-44 probegelaufen, `revoctl up/down/autostart` gegen ein
simuliertes sysfs getestet. Auf dem Zielsystem installiert (DKMS baut und
signiert, `modprobe` lädt 0.6.0), `openrevo.service` von Hand gestartet
(Array `ACTIVE`), fstab-Eintrag eingehängt, Prüfsummen stimmen.

Neustart-Test am 25.11.2026: Beim ersten Versuch kam das Array hoch, das
Dateisystem aber nicht (fehlender `by-uuid`-Link, siehe udev-Regel unten).
Mit `60-openrevo-storage.rules` beim zweiten Neustart: Unit nach 2,3 s
fertig, `fsck` und Einhängen von `/mnt/revo` automatisch, keine
Kernel-Warnung. **Ein Kernel-Update mit DKMS-Neubau steht noch aus.**

Im Kernel-Log steht beim Laden „module verification failed“: DKMS signiert
mit dem lokalen MOK, der auf dem Testsystem nicht im Firmware-Schlüsselbund
eingetragen ist. Ohne Secure Boot ist das folgenlos; mit Secure Boot müsste
der MOK erst eingetragen werden (`mokutil --import`).

## Installieren

```bash
sudo sh packaging/install.sh            # installieren oder aktualisieren
sudo sh packaging/install.sh --udev     # zusätzlich die udev-Regeln
sudo sh packaging/install.sh --uninstall
```

Das Skript

- kopiert `driver/` nach `/usr/src/openrevo-<Version>` und registriert, baut
  und installiert das Modul mit DKMS (wird bei Kernel-Updates neu gebaut),
- legt `revoctl`, `revo-inventory` und `revo-verify-read` nach
  `/usr/local/sbin`,
- installiert `openrevo.service` nach `/etc/systemd/system`,
- installiert `60-openrevo-storage.rules` nach `/etc/udev/rules.d`. Diese
  Regel ist nötig: systemd legt `/dev/disk/by-uuid`- und `by-label`-Links nur
  für eine feste Liste von Gerätenamen an, `revo*` gehört nicht dazu. Ohne
  die Regel wartet ein fstab-Eintrag mit `UUID=` beim Booten 90 s auf sein
  Gerät und gibt dann auf (so beim ersten Neustart-Test geschehen). Die
  Regel legt zusätzlich `/dev/disk/by-id/openrevo-<Array-UUID>` an.

Es lädt das Modul nicht, schaltet die Unit nicht ein und fasst keinen
Datenträger an. Es gibt weiterhin keine `MODULE_DEVICE_TABLE`: Ohne die Unit
lädt nichts von selbst.

Secure Boot: DKMS signiert mit dem eingetragenen MOK. Secure Boot nicht
pauschal abschalten. (Auf dem Testsystem ist Secure Boot aus.)

## Start beim Booten (optional, ausdrücklich einzuschalten)

```bash
sudo modprobe openrevo && sudo revoctl scan
sudo revoctl autostart revo0 rw         # oder ro; off entfernt den Eintrag
sudo systemctl enable openrevo.service
```

`autostart` trägt die **Array-UUID** in `/etc/openrevo/arrays.conf` ein
(nicht den Namen `revo0`, der sich ändern kann). `openrevo.service` ruft
beim Start `revoctl up` auf:

- Modul laden, scannen und bis zu 60 s warten, bis alle eingetragenen Arrays
  vollständig da sind (die Mitglieder erscheinen erst einige Sekunden nach
  mvsas);
- eingetragene Arrays mit `rw` auf Schreiben schalten, alles andere bleibt
  schreibgeschützt;
- **nie initialisieren oder reparieren:** fehlt ein Array oder ist es
  gesperrt, schlägt die Unit fehl und nennt den Grund
  (`systemctl status openrevo`, `revoctl status`).

Ohne `/etc/openrevo/arrays.conf` tut die Unit nichts. Beim Stoppen ruft sie
`revoctl down` auf (schreibgeschützt setzen, Mitglieder freigeben); das
scheitert, solange ein Dateisystem eingehängt ist.

### Dateisystem einhängen

Eine Zeile in `/etc/fstab`, mit der UUID des Dateisystems (`blkid /dev/revo0`):

```
UUID=<fs-uuid>  /mnt/revo  ext4  nofail,x-systemd.requires=openrevo.service  0  2
```

`x-systemd.requires` sorgt für die Reihenfolge (einhängen nach der Unit,
aushängen vor ihrem Stopp). `nofail` verhindert, dass der Rechner beim
Booten hängen bleibt, wenn die Karte fehlt oder das Array gesperrt ist.

## udev (optional)

`99-openrevo.rules` blendet die Mitglieder in UDisks aus und stößt einen
erneuten Scan an, wenn ein Mitglied spät erscheint und das Modul bereits
geladen ist. Reiner UI-Schutz; der Schutz gegen Mounten ist der Kernel-Claim.
