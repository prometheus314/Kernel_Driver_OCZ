# Änderungen

Was sich am Code geändert hat. Der Ablauf mit allen Messungen und Eingriffen
am Rechner steht in [docs/PROTOKOLL.md](docs/PROTOKOLL.md).

## 0.6.0 – 25.11.2026

Erste Version, die auf der echten Karte lief. Alle Punkte sind Folgen von
Befunden auf der Hardware.

### Neu

- **Schutz fremder Metadaten.** Liegen an den Stellen, an die OpenRevo seine
  Superblöcke schreibt, fremde Daten (z. B. ein md-Superblock bei 4 KiB),
  verlangt der Kernel `confirm=ERASE-FOREIGN-METADATA` statt `ERASE`, und
  `revoctl init` bricht ohne `--overwrite-foreign` ab. Anlass: Auf der
  Referenzkarte lag ein altes mdadm-Array.
- **`revoctl destroy`** (Modulparameter `destroy`): löscht die Metadaten
  eines schreibgeschützten, ungeöffneten Arrays nach Eingabe der Array-UUID
  und gibt die Mitglieder frei. Nötig, um die Chunk-Größe zu ändern.
- **`tools/revo-verify-read`**: lesender Abgleich von `/dev/revoN` mit den
  Mitgliedern nach dem dokumentierten Layout.
- **Feste Installation:** `packaging/install.sh` (DKMS, Werkzeuge,
  systemd-Unit), `openrevo.service`, `revoctl autostart | up | down`,
  Konfiguration in `/etc/openrevo/arrays.conf` über die Array-UUID.
- **udev-Regel `60-openrevo-storage.rules`:** legt `/dev/disk/by-uuid`,
  `by-label` und `by-id/openrevo-<UUID>` an. Ohne sie wartet ein
  fstab-Eintrag mit `UUID=` beim Booten vergeblich.
- `revo-baseline -m`: Variation von Queue-Tiefe und Requestgröße.

### Behoben

- `revo-baseline` legte sein Referenz-Mapping ab Sektor 0 an; ein alter
  md-Superblock wurde darin sichtbar, mdadm setzte `md0` darauf, das Mapping
  blieb bestehen. Jetzt ab 1 MiB wie OpenRevo, mit lauter Fehlermeldung und
  Prüfung auf Reste.
- `revo-verify-read` verglich gepuffert und meldete nach Schreibzugriffen
  über das Array veraltete Daten aus dem Seitencache der Mitglieder als
  Abweichung. Jetzt mit `O_DIRECT`.

### Bekannt

- Kein Suspend mit dieser Karte (`mvsas` hat keine Resume-Routine), siehe
  [docs/BETRIEB.md](docs/BETRIEB.md).
- Mit 128-KiB-Chunks und hoher Queue-Tiefe langsamer als dm-striped
  (vermutlich `REQ_NOMERGE` nach dem Split), siehe
  [docs/PHASE0.md](docs/PHASE0.md). Empfohlen: 512-KiB-Chunks.

## 0.5.0 – 24.11.2026

Erste vollständige Umsetzung des Plans (Phasen 0–4 virtuell, 6 vorbereitet):
Kernelmodul mit Layout-Bibliothek, Discovery, exklusivem Claim, Metadaten,
Zustandsmaschine, I/O-Pfad mit Flush/FUA, Fehler- und Entfernpfaden;
Compat-Schicht mit Compile-Probes; Werkzeuge `revo-inventory`, `revoctl`,
`revo-baseline`; Tests (Layout im Userspace und als KUnit, Inventar gegen
simuliertes sysfs, 19 Modultests in User Mode Linux mit KASAN und lockdep);
Kernel-Matrix 6.12, 6.18, 7.0, 7.3 und Mainline.
