# FW7 – Regression und 24 Stunden simulierte Laufzeit

Im Stammverzeichnis des Forks mit den Werkzeugen aus [FW1–FW6](FW1-FW6.md)
und Python 3 ausführen. Die Tests greifen auf keine Geräte zu.

```bash
./tests/fw7.sh
```

Der Lauf bricht bei einem Fehler ab. Nur ein abschließendes `FW7 PASS` gilt als
bestanden. Das Protokoll liegt in `out/fw7/results.txt`. Zwei unabhängige
Release-Builds liegen unter `out/fw7/first` und `out/fw7/second`.
Sie müssen bei identischem Commit und gleicher Toolchain bytegleich sein.
Die ursprünglichen FW1–FW6-Builds bleiben in ihrem eigenen Verzeichnis.
Bei einem anderen Commit ändern sich die eingebettete Versionsangabe und Zeit.
Der Workflow für quantar-v2 ist für eine spätere Veröffentlichung vorbereitet.

## Was wird geprüft?

- `tests/check.sh` führt die C-Tests mit ASan und UBSan aus. Ein getrennter
  pthreads-Test prüft die Reihenfolge von 100.000 Nachrichten über Ringgrenzen.
  Die HAL-Attrappe bricht bei Zugriff auf Lösch-, Programmier- oder Resetfunktionen ab.
- Die Regression umfasst 1.021 Startzeiten von 10 ms vor bis 1.010 ms nach
  dem Peer-Timeout bei anstehender Gegenrichtung. Sie prüft außerdem FCS,
  Bitstuffing, alle kurzen und langen Längenfelder, beide HDLC-Puffer bei
  Überlast, UART-Fehler, HAL_BUSY und die nächste Nachricht nach einem Timeout.
- Der Störungstest sendet 10.000 reproduzierbare Bitfolgen mit Abbruch.
  Nach genau einem vollständigen Flag muss der erste gültige Frame ankommen.
  Ohne Startflag muss der Empfänger die unvollständige Übertragung verwerfen
  und beim nächsten vollständigen Frame wieder einsteigen.
- `tests/soak.sh 1440` simuliert 1.440 Minuten am Host mit 192 Bits je 20 ms,
  einem Überlauf des Millisekundenzählers und synthetischen P25-Nutzdaten.
  Je Minute folgen 20 s Netz zum DVM, 15 s HF zum Host, 5 s gleichzeitig
  und 20 s Ruhe. Gleichzeitig ist ein Belastungsfall für die Schnittstellen.
  Der Test verwendet die Firmwarefunktionen für Senden, Empfangen, Parser
  und Zeitüberwachung. Ein separater bitweiser Referenzencoder erzeugt und
  prüft die Leitungsdaten einschließlich FCS, Flags und RR.
- Die erwarteten Werte für einen Tag sind 1.800.000 TX- und 1.440.000
  RX-Sprachframes, 17.280 RR, 1.440 Inaktivitätsereignisse und 14.400
  F4-Meldungen. Jeder falsche Ausgangsbitwert, fehlende Sprachframe oder
  unerwartete Überlauf im Dauerlauf bricht den Test ab.
- Der Buildtest prüft BIN und ELF, Stackpointer, Thumb-Startadresse,
  die reservierte Konfigurationsseite und die V2-Versionskennung.

## Grenzen

Die Uhr ist simuliert. Kein Nachweis für 24 Stunden realen Betrieb, elektrische
Taktqualität, Interruptlatenzen, Watchdog-Reserven oder das Verhalten der Quantar.
Das Modell behandelt die Voice-Nachrichten an den UART-Grenzen ohne echte
USB-Latenz. Der Test am zweiten Board gehört zu FW8.
