# Packaging (Phase 6 – vorbereitet, nicht getestet)

Nichts in diesem Verzeichnis wurde bisher installiert oder ausgeführt.

## DKMS

```bash
ver=0.5.0
sudo mkdir -p /usr/src/openrevo-$ver
sudo cp -r driver/. /usr/src/openrevo-$ver/
sudo cp packaging/dkms.conf /usr/src/openrevo-$ver/
sudo dkms add openrevo/$ver && sudo dkms build openrevo/$ver && sudo dkms install openrevo/$ver
```

- Die Installation lädt das Modul nicht, scannt nicht und aktiviert kein
  Aggregat. Es gibt absichtlich keine `MODULE_DEVICE_TABLE`, also auch kein
  automatisches Laden beim Booten.
- Secure Boot: DKMS signiert mit dem eingetragenen MOK. Secure Boot nicht
  pauschal abschalten. (Auf dem Testsystem ist Secure Boot derzeit aus.)
- Entfernen: `sudo dkms remove openrevo/$ver --all`.

## udev (optional)

`99-openrevo.rules` blendet die Mitglieder in UDisks aus und stößt einen
erneuten Scan an, wenn ein Mitglied spät erscheint und das Modul bereits
geladen ist. Reiner UI-Schutz; der Schutz gegen Mounten ist der Kernel-Claim.
