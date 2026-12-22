# Quantar V2, Stand 2.2.0-quantar.1

Lokaler Teststand auf Basis von DVMProject/dvmv24 069034ca (V2.2.0).
Ziel ist der STM32F103C8 mit CP2102N. Der V1-USB-Pfad ist kein Testziel.
Keine Freigabe für den Funkbetrieb. Der Build öffnet keine Schnittstelle.

## FW1 – Herkunft und Build

Die Ausgangsversion wurde über die Versionsabfrage und eine doppelte Auslesung des zweiten Boards dokumentiert. Das vollständige Abbild einschließlich der privaten Konfigurationsseite bleibt außerhalb des Repositorys.

Benötigt werden Bash, Git, Make, CMake ab 3.22, arm-none-eabi-gcc und Newlib
mit Nano-Specs. Getestet mit Ubuntu Noble, GCC 13.2.1, Binutils 2.42,
Newlib 4.4.0 und CMake 3.28.3. Für die Hosttests werden GCC mit ASan/UBSan
und pthreads benötigt. Im Stammverzeichnis des Forks ausführen.

```bash
./tests/check.sh
./build-v2.sh out/a
./build-v2.sh out/b
cmp out/a/dvm-v24-v2.bin out/b/dvm-v24-v2.bin
(cd out/a && sha256sum -c SHA256SUMS)
```

Der Build verwendet je ein neues Verzeichnis und den Commitzeitpunkt in UTC.
Das Datum in der Versionsmeldung ist dadurch reproduzierbar. Nur saubere
Checkouts vergleichen. Der Linker reserviert die letzte 1-KiB-Seite bei
0x0800FC00 für die DVM-Konfiguration. Der Build enthält keinen Programmierschritt.

## FW2 – Diagnose

Die Firmware liest die Reset-Flags vor der Initialisierung und löscht danach
die Flags für den nächsten Start. Das obere Byte von RCC_CSR erscheint beim
Start und alle 30 Sekunden über den vorhandenen DVM-Debugkanal. Bitmasken
sind kombinierbar. Ein Watchdog-Flag zeigt den Resetmechanismus, nicht dessen Ursache.

| Maske | Bedeutung |
|---|---|
| 0x04 | NRST-Pin |
| 0x08 | Versorgung / Power-on |
| 0x10 | Software-Reset |
| 0x20 | Unabhängiger Watchdog |
| 0x40 | Fenster-Watchdog |
| 0x80 | Low-Power-Reset |

P25Link protokolliert die folgenden F4-Meldungen als P25DVM mit drei Werten.
Die Zähler laufen seit dem Boot. Für negative Werte des signierten
Debugprotokolls 65536 addieren. Differenzen modulo 65536 bilden.

| Meldung | Werte in Reihenfolge |
|---|---|
| HDLC abort/format/RXfull | Abbruchfolgen, Formfehler, volle RX-Queue |
| HDLC idle/RR/TXfull | inaktiv gewordene Peers, eingereihte RR, verworfene TX-Frames |
| VCP UART/RXfull/TXfull | UART-Fehler, RX-Überläufe, nicht eingereihte Hostnachrichten |
| VCP invalid/timeout/resetCSR | ungültige Längen, unvollständige Nachrichten, Reset-Flags |

Die bisherigen RX/TX/ER-Meldungen bleiben erhalten. ER zählt verworfene
geprüfte HDLC-Frames. Bit- und Formatfehler werden separat gezählt.

## FW3 und FW4 – Verbindung und Empfang

Bei erkannter Synchronisation wird alle fünf Sekunden RR eingereiht, auch
vor dem ersten RR der Gegenstelle und unabhängig vom UI-Datenverkehr.
Nach zehn Sekunden ohne gültigen Frame wird ein bestätigter Peer als inaktiv
markiert. Das nächste RR bestätigt ihn wieder. UI-Empfang erfordert keine
RR-Bestätigung. Es gibt keine einsekündige RX-Sperre und keine Löschung der
TX-Queue wegen Inaktivität. Abbruchfolgen führen zur Flaggensuche, ein
FCS-Fehler verwirft nur den betreffenden Frame. Ein acht Bit langes Fenster
trennt das Flag von bitgestopften Daten. Ein einzelnes Flag kann zwei
aufeinanderfolgende Frames trennen.

## FW5 und FW6 – Puffer und Interrupts

Der Timer dekodiert Bits und übergibt vollständige längenmarkierte Frames.
Die Hauptschleife prüft FCS und erzeugt Debugmeldungen. Ringpuffer haben
je einen Produzenten und Konsumenten. Atomare Indizes geben vollständige
Nachrichten frei. Bei Platzmangel wird der neue Frame verworfen und gezählt.
Der V2-UART sendet maximal 255 Byte pro Transfer und behält Daten bei HAL_BUSY.
Statusabfragen leeren keine Puffer. Nach gemeldetem UART-Empfangsfehler wird
die unzuverlässige Eingabe verworfen und der Parser neu synchronisiert.
Die VCP-Konfigurationsroutine verarbeitet auch das letzte unvollständige
32-Bit-Wort innerhalb der Nutzdaten und füllt fehlende Bytes mit 0xFF.

## Grenzen

Hosttests simulieren Zeit, den UART und die Gegenstelle. Gemessene ISR-Laufzeit,
reale RR-Verträglichkeit während Sprache, Reset-Ursache des früheren Vorfalls,
Watchdog-Verhalten und Funkqualität sind offen. Die ursprüngliche Ursache
der Fehlversuche ist noch nicht bestätigt. Die [FW7-Hosttests](FW7.md) ergänzen diese Prüfungen. Die ersten FW8-Ergebnisse stehen in der [README](README.md).
