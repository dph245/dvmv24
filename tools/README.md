# DVM-V24 V2 auslesen

Linux mit Python 3 und fuser (psmisc). Die normale Firmware und der STM32-ROM-Bootloader
sind zwei verschiedene Betriebsarten. Zuerst P25Link stoppen und sicherstellen, dass
der Port frei ist. Beim Neustart erfolgt die konfigurierte Startansage.

## Versionsabfrage im normalen Betrieb des DVM

    cd ~/dvmv24-tools
    python3 dvmv24-tool.py --version

Standardport ist /dev/ttyUSB0. Bei Bedarf --port /dev/ttyUSB1 ergänzen.
Der Befehl sendet nur FE 03 00 mit 115200 Baud. Die Chip-ID wird nicht ausgegeben.
Geschlossene Boot-Lötbrücken können beim Öffnen des Ports den Controller zurücksetzen.

## Original sichern

### Automatisch über den CP2102N

Nur für die V2 mit beiden geschlossenen Lötbrücken UBT0 und URST.
Vorher P25Link stoppen. Der Befehl löst zwei Hardware-Resets aus.

    cd ~/dvmv24-tools
    python3 dvmv24-tool.py --backup ~/dvm-backups --auto-boot

RTS wählt BOOT0, die fallende DTR-Flanke setzt den Controller zurück.
Nach dem Auslesen versucht das Werkzeug auch bei Abbruch den normalen
Start per Hardware-Reset. Bei Kabelverlust oder Prozessabbruch ist das
nicht garantiert. Vor dem Dienststart den normalen Betriebsmodus prüfen.
Der Dienst wird vom Werkzeug weder gestoppt noch gestartet.

### Manuell

Nur wenn der STM32F103C8 bereits im ROM-Bootloader ist und auf die erste
Synchronisation wartet, bei freiem Port und gestopptem Dienst ausführen.
Bei offenen UBT0/URST kann das Werkzeug diesen Modus nicht selbst herstellen.
Der Software-Einstieg der Firmware verändert die letzte Flash-Seite. Für eine
unveränderte Sicherung ist Auslesen über SWD mit ST-Link oder ein hardwareseitiger
Bootloader-Einstieg erforderlich. Bei Leseschutz abbrechen und keinen Schutz entfernen.

    python3 dvmv24-tool.py --backup ~/dvm-backups --rom-active

### Umfang und Prüfung

Das Werkzeug prüft die Gerätefamilie 0x410 und liest gemäß ST AN3155 die
64 KiB des C8 ab 0x08000000 zweimal, inklusive letzter Konfigurationsseite.
Es prüft die Startvektoren und speichert nur übereinstimmende Abbilder in
einem neuen privaten Unterordner. Dort mit sha256sum -c SHA256SUMS prüfen.
Option Bytes, System-ROM und RAM sind nicht enthalten. Bei --rom-active bleibt die Hardware
im Bootloader. Erst in den normalen Bootmodus zurückkehren und den DVM
neu starten, dann P25Link wieder starten. Keine Firmware-Schreibfunktion.

## Test ohne Gerät

    python3 -B test_dvmv24.py

Der Test benutzt simulierte Geräte und temporäre Dateien. Er ist kein
Nachweis eines erfolgreichen Backups am realen Controller.
