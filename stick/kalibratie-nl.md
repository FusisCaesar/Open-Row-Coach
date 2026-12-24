# Roeikaart – bladhoogte kalibreren (4×)

**Doel:** vergelijken wat de bladen echt doen met wat de sensoren berekenen. Reken op 20–25 minuten. Kies vlak water, weinig wind en voldoende vrije ruimte.

Datum: ________  Boot: ________  Sessie S____  Plek: ____  bakboord-ID ____ / stuurboord-ID ____

## Menu op de StickS3

Bedien het hele menu met **knop A**. Druk **twee keer kort** om het menu te openen bij de huidige zendfrequentie. Druk **één keer** om naar de volgende keuze te gaan en wacht tot de markering verspringt (ongeveer een halve seconde). Druk **twee keer kort** om de gemarkeerde keuze te bevestigen.

- **20 Hz**, **30 Hz** of **40 Hz**: geldt direct en blijft per stick bewaard. Standaard is 20 Hz. Controleer de waarde onder het ID. De lokale IMU-meting blijft 100 Hz.
- **Start CAL** bij `READY`: start de lokale opname. Controleer of `REC mm:ss` oploopt.
- **Stop CAL** bij `REC`: stop en bewaar de opname. Controleer of `CAL SAVED` verschijnt.
- **Delete CAL** bij `SAVED`, `FULL` of `PARTIAL`: download de opname eerst als je deze wilt bewaren. Controleer het ID op het bevestigingsscherm. Druk één keer op A om te annuleren of twee keer om de opname op deze stick definitief te wissen. Laat de stick aan tot `READY` verschijnt. **Start CAL** staat dan al geselecteerd; druk twee keer om opnieuw te starten.
- **Power off**: druk op het bevestigingsscherm twee keer kort op A om uit te schakelen of één keer om te annuleren. Een lopende lokale opname wordt eerst opgeslagen.
- **Back**: sluit zonder wijziging. Na 30 seconden zonder bediening sluit het menu ook.

Op de kalibratiestick zie je alleen de CAL-optie die op dat moment mogelijk is. Wissen heeft geen invloed op de Tab5-opname of de gekozen zendfrequentie. Buiten het menu blijft A lang indrukken de nulstand instellen. B kort wisselt tussen de twee schermen en B lang blijft een sneltoets om de lokale opname te starten of te stoppen.

## Korte test op de Tab5 (fase 1)

Gebruik de nieuwe Tab5-firmware en `sticks3_cal` op de te testen riemen. De test verandert de slagherkenning of nulstand **niet**. Doe de stiltest veilig aan het vlot, met iemand die de boot in balans houdt en de Tab5 bedient.

1. Tik bij **Crew** op de rij van je plek. Of ga via **Settings → Oar sensors → plek → DETAILS / TEST**. Controleer de ID's. Kies **Beide** of één zijde. Gewone sticks tonen alleen de bestaande trackerwaarden.
2. Vul onder **Afstelling** de maten in cm in. De sensorafstand is negatief aan de kant van het handvat en wordt alleen gelogd. De maten zijn tijdelijk.
3. Kies **Bron: meetas**. Tik per riem op **As** om door `+X`, `-X`, `+Y`, `-Y`, `+Z`, `-Z` te lopen. Kies de as langs de steel, positief naar het blad. Controle: met het blad plat op water is de helling licht negatief, bij optillen wordt hij groter en bij draaien rond de steel verandert hij nauwelijks. `--` betekent onbekend. Kies vóór de test; bij een verkeerde as sluit je de test en begin je opnieuw.
4. Druk onderaan op **START** voor een gewone Tab5-opname, indien nog niet gestart. Tik op **Test starten**. Vanaf nu schrijft de Tab5 de diagnose automatisch naar de SD-kaart. Voor een volledige lokale 100 Hz-opname vanaf de stiltest: kies **Start CAL** op elke stick en controleer `REC` op beide schermen.
5. Tik per opdracht op **Start**. Na 3 s aftellen meet de Tab5 bij stappen 1–5 automatisch zodra de geselecteerde riemen samen 2 s stil zijn. Controleer het resultaat en kies **Herhaal** of **Volgende**. **Overslaan** markeert een stap als overgeslagen. Zonder stap 1 ontbreken de relatieve metingen. Bij stap 2 is de controle onbekend als de stick nog geen nul heeft. Voor een handmatige controle eerst met de riem dwars knop A 2 s vasthouden, wegdraaien en opnieuw dwars leggen.
6. Draai bij stap 6 tien keer van plat naar opgedraaid en terug, op vaste hoogte, steeds 1 s per stand. Stap 7 telt twintig door de Tab5 herkende halen. Wacht na de laatste haal enkele seconden. Onderbreek een mislukte poging met **Annuleren** en herhaal de stap.
7. Bekijk **Resultaten**. Sluit de test, kies **Stop CAL** op elke opnemende stick en stop de Tab5-sessie met **STOP**. Download via `python tools/fetch.py COM10 latest`. Controleer `S####_oardiag.csv` naast `_oarlive.csv`, `_oars.csv`, `_info.csv` en de bootgegevens. Het diagnosebestand blijft lokaal en gaat niet naar de online analyse.

**Wat zie je?** Alle hoeken zijn in graden. `Slag` is de horizontale hoek van de stick, zonder uitlijning van de Tab5. Bij `Meetas: niet gekalibreerd` zie je al de helling bij **Zij** en de rolhoek van de sensor bij **Kop**. De lijn door het draaipunt is horizontaal, geen waterlijn. Bij een verticale meetas is de rolhoek onbekend. Na stap 1 toont `Bron: meetas` de draaihoek vanaf plat (0 = plat) en de hoogteverschillen van bladmidden en hand t.o.v. de watermeting. Handpunt: 4 cm van het uiteinde.

`Bron: stick` toont de bestaande bladhoek (0 = opgedraaid), helling en geschatte hoogten boven water met de ingestelde dolhoogte. Zolang de stick deze hoeken nog niet kent, gebruikt het scherm de meetas als er diagnosegegevens zijn. De aanzichten zijn schematisch.

**Beoordeling:** dwars ±2°, opgedraaid 90° ±3°, hoogten ±2 cm, verschil tussen hoogste en laagste helling bij draaien maximaal 1°. Bij het roeien is een finish binnen 250 ms van een recente boothaal met de eigen inpik meer dan 550 ms daarvan een waarschuwing. `OK` vereist 20 overeenkomende inpikken (±300 ms) zonder waarschuwing. Dit is geen bewijs van een omkering.

**CSV:** `t_s` is de Tab5-klok bij verwerking, `imu_ms` en `angle_ms` zijn de stickklokken van de twee pakkettypen. `live` en `sample` bevatten diagnosepakketten, `snapshot` het resultaat per poging (`attempt`). Bij stilstand zijn slaghoek, meetashelling en draaihoek in een snapshot gebaseerd op het stabiele gemiddelde; de vectoren komen uit het laatste pakket. `up_*` / 16384 is de opwaartse eenheidsvector, `shaft_*` / 127 de geleerde as (alleen geldig bij vlag 8). `raw_kind` wisselt: `accel` / 2048 in g of `gyro` / 16 in graden/s. `none` betekent geen vers pakket. Eén op de vier pakketten is een diagnosepakket: bij 20, 30 of 40 Hz is het doel respectievelijk 5, 7,5 of 10 diagnosepakketten per seconde. Door radiotiming en pakketverlies kan de Tab5 er minder ontvangen.

## Uitgebreide roeiproef (optioneel)

## Voor het wegvaren

- Controleer alle acht sensoren, bevestigingen, lading en de SD-kaart. Noteer per riem de lengte, binnenhendel en afstand van dolpen tot sensor. Laat elke sensor op dezelfde riem zitten.
- Start één Tab5-opname met **Raw IMU logging** aan. Controleer `REC S####` en `raw IMU 100 Hz`. Laat de opname doorlopen tijdens de pauzes.
- Kies op **beide kalibratiesticks van de testplek** **Start CAL** als `CAL READY` zichtbaar is. Controleer op elk scherm `REC mm:ss`. Het scherm mag daarna uitgaan. Kort indrukken om te kijken, niet opnieuw vasthouden.
- Laat zo mogelijk iemand vanaf de kant of een begeleidingsboot filmen, liefst op bladhoogte, van opzij en met 60 beelden/s. Houd blad én waterlijn in beeld. Film bij de stiltest ook een maatlat op dezelfde afstand van de camera als het blad. Benoem de kant en de blokletter hardop. Noteer de Tab5-tijd per blok.
- **Inroeien:** 30–40 gewone halen. Controleer bij stilstand of de sticks hun nul hebben gevonden. Verander de nul of de montage daarna niet meer.

## Stiltest – voor én na de blokken

De ploeg houdt de boot in balans. Alleen de testplek voert de test uit. Houd de riemen dwars op de boot. Test zo nodig één zijde tegelijk. Meet bij een plat blad de hoogte van het midden van het blad boven het plaatselijke water. Noteer de werkelijke hoogte als die afwijkt.

1. 30 seconden: bladen plat op het water laten rusten.
2. 30 seconden: bladen plat, ongeveer 10 cm boven het water.
3. 30 seconden: bladen plat, ongeveer 20 cm boven het water.
4. 10 keer rustig op- en afdraaien. Houd de **steel op dezelfde hoogte** en de bladen ruim vrij van het water. De gemeten helling hoort vrijwel gelijk te blijven.
5. 10 keer met platte bladen langzaam van het water naar 20 cm en terug.

## Samen roeien – 10 blokken van 20 halen

Houd de haallengte en de druk gelijk, behalve waar anders aangegeven. Neem ongeveer 15 seconden rust tussen de blokken. Noteer afwijkingen, golven of gemiste halen. Sla een oefening over als de balans of veiligheid het niet toelaat.

- [ ] A ____:____ – 20 halen, tempo 20 – normaal roeien.
- [ ] B ____:____ – 20 halen, tempo 20 – met vast blad (de hele cyclus opgedraaid).
- [ ] C ____:____ – 20 halen, tempo 20 – normaal afdraaien, zo laag mogelijk watervrij.
- [ ] D ____:____ – 20 halen, tempo 20 – plat blad op ongeveer 10 cm in het midden van de recover.
- [ ] E ____:____ – 20 halen, tempo 20 – plat blad op ongeveer 20 cm in het midden van de recover.
- [ ] F ____:____ – 20 halen, tempo 20 – heel lichte druk.
- [ ] G ____:____ – 20 halen, tempo 20 – stevige druk, zelfde tempo en lengte.
- [ ] H ____:____ – 20 halen, tempo 24 – normale druk en bladvoering.
- [ ] I ____:____ – 20 halen, tempo 28 – normale druk en bladvoering.
- [ ] J ____:____ – 20 halen, tempo 20 – herhaal A om verloop te meten.

**Herhaal de stiltest.** Kies daarna **Stop CAL** op elke opnemende stick en controleer of `CAL SAVED` verschijnt. Stop pas daarna de Tab5. Schakel de sticks niet uit vóór het opslaan.

## Techniek – thuis voorbereiden en uitlezen

Alleen de sticks die de diagnose moeten sturen hebben de aparte `sticks3_cal`-firmware nodig. De Tab5 heeft voor de wizard de nieuwe `tab5`-firmware nodig. De kalibratiestick gebruikt de ruimte van de tweede firmwarepartitie en SPIFFS. Maak eerst een reservekopie van je opnamen.

Sluit één stick via USB aan en kies **Oar sensor (StickS3 Calibration)** in de [webinstaller](https://fusiscaesar.github.io/Open-Row-Coach/#calibration). Laat **Erase device** uitgevinkt om de koppeling met de Tab5 te behouden. Controleer of `CAL READY` verschijnt. Staat er `CAL PREP`, bijvoorbeeld na een draadloze update? Gebruik dan de USB-opdracht onder **Wissen** om alleen de opnameruimte te wissen. Je kunt ook opnieuw installeren met **Erase device** aangevinkt. Dit wist alle opnamen, instellingen en de koppeling. Koppel de stick daarna opnieuw.

Zelf bouwen kan ook. Gebruik de opdrachten vanuit de hoofdmap van het project. Vervang `COM11` steeds door de juiste poort.

```powershell
python -m platformio run -d stick -e sticks3_cal -t upload --upload-port COM11
python tools/stick_cal.py COM11 --status
```

Doe **vóór de training** een proefopname van 30 seconden op beide sticks. Controleer of de tijd oploopt, of de Tab5 beide sticks ziet en of je de CSV kunt uitlezen. Maak daarna pas ruimte voor de echte opname.

- `CAL READY`: klaar voor één opname. Houd B twee seconden ingedrukt om te starten en nogmaals om te stoppen, of gebruik **Start** en **Stop & save** via de gekoppelde Tab5. Zonder USB start de lege stick ook automatisch na twee opeenvolgende herkende halen met minimaal 45° slag en 45° bladdraai. De stiltest en eerste halen ontbreken dan lokaal. `REC` blijft in het geheugen opnemen als het scherm slaapt.
- `CAL SAVED` of `CAL FULL`: eerst downloaden. De stick overschrijft niets. De capaciteit is 192.000 metingen, circa 32 minuten bij 100 Hz. Bij `FULL` stopt de opname vanzelf.
- `CAL PARTIAL` of `CAL ERROR`: download beschikbare volledige blokken, controleer de bestanden en gebruik de stick niet voor een nieuwe meting tot het probleem is opgelost.
- `CAL PREP`: de opslag is niet leeg en bevat geen herkenbare opname aan het begin. Bereid de stick alleen voor als de oude inhoud weg mag.

**Download** elke stick apart met `python tools/stick_cal.py COM11`. Dit schrijft een CSV in `recordings/calibration/`. Controleer ID, duur en meetwaarden. Download de Tab5-sessie met bijvoorbeeld `python tools/fetch.py COM10 latest`. Bewaar beide stick-CSV’s, de volledige Tab5-sessie, video en deze ingevulde lijst samen.

**Wissen is apart en definitief.** Pas na controle en een reservekopie: kies **Delete CAL** of gebruik `python tools/stick_cal.py COM11 --erase 4BE3`. Vervang `4BE3` door het viercijferige hexadecimale ID van de aangesloten stick. Bij `PREP` is **Delete CAL** niet beschikbaar. Wacht op `READY`. Herhaal voor de andere stick.

De sticks hebben elk een eigen klok. `elapsed_s` telt vanaf het begin van de opname; `stick_us` vanaf het opstarten. Gebruik de sensor-ID en de gelijke hoek-, draai- en hellingspatronen in `S####_oarlive.csv` om de tijden achteraf te koppelen. De ruwe assen staan in g en graden per seconde; de hoeken zijn de gelijktijdige schattingen van de stick. Een lege hoek is geen nulmeting.
