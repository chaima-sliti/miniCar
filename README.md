# Sécurité embarquée d'un véhicule connecté — bus CAN + IDS

Maquette de **véhicule tout-terrain connecté** et banc d'essai de cybersécurité
sur **bus CAN**. Le projet reconstitue un réseau automobile miniature (calculateur
moteur sur **ESP32**, tableau de bord, attaquant) monté sur un **châssis tout-terrain**,
afin d'étudier les attaques sur le bus CAN — **DoS, Fuzzy, Spoofing** — et de préparer
un système de détection d'intrusion (IDS) à base d'IA.

> Document de cadrage : [`docs/Analyse_technique_et_etude_des_risques.docx`](docs/Analyse_technique_et_etude_des_risques.docx)

## Architecture

| Rôle | Matériel | Transceiver / CAN |
|------|----------|-------------------|
| Calculateur (ECU) tout-terrain | ESP32 + SN65HVD230 | SN65HVD230 (TWAI intégré) |
| Tableau de bord + IDS | Carte VIEWE ESP32-S3 (écran 7" tactile) | SN65HVD230 (TWAI intégré) |
| Attaquant | ESP32 / ESP32-S3 | SN65HVD230 ou MCP2515 |

- **Bus :** CAN 2.0A, **500 kbit/s**, topologie en ligne (CANH, CANL, masse commune),
  terminaison **120 Ω uniquement aux deux extrémités**.
- **Trames :** `0x100` toutes les 20 ms (throttle, rpm, speed, compteur),
  `0x200` toutes les 50 ms (frein, compteur).

Brochage détaillé : [`WIRING_PINS.pdf`](WIRING_PINS.pdf).

## Contenu du dépôt

| Dossier | Description |
|---------|-------------|
| `CarDash/` | Tableau de bord VIEWE ESP32-S3 (LVGL) : réception CAN + cluster RPM/vitesse/frein |
| `ecu_ps3_dash_test/` | ECU de test piloté à la manette PS3, émet les trames `0x100`/`0x200` (sans moteurs) |
| `esp32_ps3_robot/` | Véhicule tout-terrain ESP32 (ECU) piloté à la manette PS3 : moteurs BTS7960 + diffusion CAN |
| `esp32_attacker/` | Attaquant ESP32 (TWAI/SN65HVD230) — DoS, Fuzzy, Spoofing, pilotable via hotspot WiFi |
| `esp32_attacker_mcp2515/` | Même attaquant en version MCP2515 (SPI) |
| `uno_attacker_maxspeed/` | Attaquant Arduino Uno + MCP2515 : spoofing « vitesse max » de `0x100` |
| `can_bus_test/` | Diagnostic du bus : envoie une trame/s et rapporte la santé du bus |
| `test_ps3/` | Test minimal de connexion de la manette PS3 |
| `docs/` | Analyse technique et étude des risques |

## Attaques implémentées

- **DoS** — inondation de l'ID `0x000` (priorité maximale) pour saturer le bus.
- **Fuzzy** — ID et données aléatoires à haute fréquence.
- **Spoofing** — fausses trames `0x100` plus rapides que l'ECU réel, affichant
  par exemple une vitesse maximale sur le tableau de bord.

> ⚠️ Projet **pédagogique**, à utiliser uniquement sur la maquette de banc d'essai.
> Ne jamais connecter ce matériel au bus d'un véhicule réel.

## Démarrage

1. Ouvrir chaque sketch `.ino` dans l'IDE Arduino (ou Arduino CLI).
2. Sélectionner la carte correspondante (ESP32-S3, ESP32 Dev Module).
3. Pour un nœud attaquant MCP2515, régler le quartz (8 ou 16 MHz) dans le code.
4. Câbler le bus (120 Ω aux extrémités, masse commune) puis téléverser.
5. Moniteur série à **115200 bauds**.

Bibliothèques utilisées : LVGL / esp_display_panel (VIEWE), `Ps3Controller`,
`mcp_can` (coryjfowler).
