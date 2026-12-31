# TSTelemetryServer Plus

Erweiterte Fassung von [TSTelemetryServer](https://github.com/OrkenWhite/TSTelemetryServer) (OrkenWhite):
ein Telemetrie-Plugin für *Euro Truck Simulator 2* und *American Truck Simulator*, das auf
TCP-Port **3101** einen Server startet und die Telemetrie als JSON an alle Clients sendet.

Läuft mit der **nativen Linux-Version**, unter **Proton/Wine** und unter **Windows**.

## Download

Fertige Dateien gibt es unter **Releases**:

| Datei | Für |
|---|---|
| `libTSTelemetryServer.dll` | Windows und Proton |
| `libTSTelemetryServer.so` | native Linux-Version |
| `TSTelemetryServer_channels.example.txt` | optionale Zusatzkanäle |

Die DLL ist statisch gelinkt und braucht unter Proton **keine** zusätzlichen MinGW-DLLs
(`libstdc++-6.dll` usw.). Der Build prüft das automatisch.

## Installation

1. Datei in den Plugin-Ordner des Spiels legen (Ordner `plugins` ggf. anlegen):
   - Windows/Proton: `<Spielordner>/bin/win_x64/plugins/`
   - native Linux-Version: `<Spielordner>/bin/linux_x64/plugins/`
2. Spiel starten und die Abfrage zu den SDK-Funktionen bestätigen.
3. Test: `python3 -c 'import socket; s=socket.create_connection(("127.0.0.1",3101)); print(s.recv(2000).decode())'`

Wer vorher die MinGW-DLLs (`libstdc++-6.dll`, `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`)
neben die `eurotrucks2.exe` kopiert hat, kann sie mit dieser DLL wieder entfernen.

## Neu gegenüber dem Original

- **SCS SDK 1.17** (ETS2 Telemetrie 1.22 / ATS 1.08, Spielversion 1.62)
- **`mandatoryBreak`**: Zeit bis zur nächsten Pflichtpause in Spielminuten (neuer SDK-Kanal)
- **`configs`**: alle Konfigurationen ohne eigene Struktur, mit allen Attributen, z. B.
  - `configs.car_job`: Fahrzeugüberführungen (Ziel, Firma, Einnahme, Kundenwünsche, …)
  - `configs.bus_job`: Bus-Aufträge der Coaches-Erweiterung mit allen Etappen
    (siehe [Bus-Aufträge](#bus-aufträge))
  - Leere Konfiguration (Auftrag beendet) entfernt den Eintrag wieder.
- **`busJob.averageSatisfaction`**: aktuelle Zufriedenheit der Fahrgäste
- **`extra`**: frei wählbare Zusatzkanäle aus `TSTelemetryServer_channels.txt`
  (siehe unten), z. B. um undokumentierte Bus-Kanäle zu testen
- **Gameplay-Events** übertragen jetzt auch Vektor-Attribute; neue Events wie
  `car_job.delivered` (mit `vehicle.damage`), `bus_job.completed` und `bus_job.cancelled`
  kommen ungefiltert an
- **Fehlerbehebungen**
  - MinGW-Build: doppelte Definition von `ssize_t`
  - Anhänger-Kanalnamen zeigten bei der Registrierung auf bereits freigegebenen Speicher
- **nlohmann/json** wird beim Build automatisch geladen, kein Submodul nötig
- **GitHub Actions** bauen DLL und .so bei jedem Push und veröffentlichen sie bei Tags `v*`

## Bus-Aufträge

Bus-Daten gibt es nur in ETS2, laut SDK ab Spielversion 1.61. Solange ein Auftrag aktiv
ist, enthält jeder Frame `configs.bus_job`:

| Attribut | Bedeutung |
| --- | --- |
| `bus.stages.count` | Anzahl der Etappen |
| `bus.stages.current` | aktuelle Etappe, ab 0 gezählt |
| `bus_job.market` | `quick_job`, `company_job` oder `tourist_job` (ab 1.62) |
| `income` | erwartete Einnahme ohne Abzüge (ab 1.62) |
| `planned_distance.km` | geplante Strecke (ab 1.62) |
| `source_stop.type[n]`, `.id[n]`, `.name[n]` | Starthaltestelle der Etappe `n` |
| `destination_stop.type[n]`, `.id[n]`, `.name[n]` | Zielhaltestelle der Etappe `n` |
| `source_stop.departure_time.planned[n]`, `.actual[n]` | Abfahrt geplant / tatsächlich |
| `destination_stop.arrival_time.planned[n]`, `.actual[n]` | Ankunft geplant / tatsächlich |
| `source_stop.entering_passengers.planned[n]` | geplante Einsteiger |
| `destination_stop.leaving_passengers.planned[n]` | geplante Aussteiger |

Zeiten sind absolute Spielzeit in Minuten wie `gameTime`; die Restzeit ist also
`planned - gameTime`. Die `actual`-Werte erscheinen erst nach Abfahrt bzw. Ankunft.

`busJob.averageSatisfaction` ist die aktuelle Zufriedenheit der Fahrgäste. Ohne aktiven
Bus-Auftrag steht dort `0`; ob ein Auftrag läuft, zeigt das Vorhandensein von
`configs.bus_job`.

Am Ende kommt eines dieser Gameplay-Events:

- `bus_job.completed` mit `revenue`, `earned.xp`, `passenger.satisfaction` (0 bis 1),
  `distance.km` und `delivery.time`
- `bus_job.cancelled` mit `cancel.penalty`

## Zusatzkanäle finden

Einen Kanal für den Türstatus gibt es auch in den Headern des SDK 1.17 nicht. Ob das Spiel
einen anbietet, lässt sich so prüfen:

```bash
tools/find_channel_names.sh ".../Euro Truck Simulator 2/bin/win_x64/eurotrucks2.exe" \
    > TSTelemetryServer_channels.txt
```

Die Datei neben die DLL legen und das Spiel starten. In `game.log.txt` steht dann für
jeden Namen `registered as <Typ>` (Kanal existiert) oder `not found`. Gefundene Kanäle
erscheinen in jedem Frame unter `extra`. Nicht gefundene Zeilen kann man löschen.

## Selbst bauen

### Windows-DLL unter Linux (MinGW)

```bash
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
```

Arch/CachyOS: `sudo pacman -S mingw-w64-gcc cmake`

### Linux

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Release veröffentlichen

```bash
git tag v1.0.0
git push origin v1.0.0
```

GitHub Actions baut dann beide Dateien und hängt sie an ein neues Release.

## JSON-Ausgabe

Jede Nachricht hat die Form `{"payloadType": "frame" | "gameplayEvent", "payload": {...}}`.
Ein Beispiel-Frame steht in `example_frame.json`, die Struktur in `include/telemetry_*.h`.

## Lizenz

LGPL-3.0 wie das Original, siehe `COPYING` und `COPYING.LESSER`.
Die Änderungen gegenüber dem Original sind in der Git-Historie nachvollziehbar.

Das SCS Telemetry SDK steht unter der MIT-Lizenz (`include/scs_sdk/LICENSE`),
nlohmann/json ebenfalls unter MIT.
