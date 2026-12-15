# OSC---MIDI · DrumBridge

Compagnon du logiciel Interface-Z. DrumBridge reçoit les frappes en OSC et les transmet en MIDI ou en OSC.

Ouvrir DrumBridge.app. Fermer le patch Max s’il utilise déjà le port UDP 3002.
Entrée OSC sur toutes les interfaces IPv4, à utiliser sur un réseau de confiance.
Format attendu : /OSCNOTEON 9 36 105 (canal, note, vélocité entière 0–127).
Le canal entrant est comparé tel quel. Sortie OSC par défaut vers 127.0.0.1:1234.
Pour le MIDI, choisir MIDI puis le port virtuel DrumBridge ou un périphérique.
Canal MIDI 10 par défaut, durée 60 ms, vélocité zéro = Note Off.

Sélectionner une ligne puis Learn. La frappe suivante remplace sa note entrante sans être envoyée.
Test envoie une vélocité de 100 sans filtrage. Le filtre ignore une vélocité identique à la précédente sur la même ligne.
Exporter et importer concernent les lignes JSON [note, adresse, note de sortie].
Les réglages et lignes sont mémorisés à la fermeture. Le mode de sortie démarre toujours sur OSC.

## Compilation
Placer pxs-core (avec RtMidi) et pxs-qt à côté de ce dossier. Qt 6, CMake, Ninja et C++20 requis.

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    build/DrumBridge.app/Contents/MacOS/DrumBridge --self-test

Le test utilise les ports locaux 49302 et 49124 et une source MIDI virtuelle temporaire.

## Enregistrement
REC capture jusqu’à 30 secondes de notes et vélocités OSC du canal sélectionné, avant mapping et filtre. Stop termine la prise ou arrête la lecture. Lecture rejoue les événements avec leur timing et les réglages actuels. L’entrée live reste active.

Chaque prise non vide est sauvegardée à l’arrêt dans ~/Documents/DrumBridge/Recordings avec un nom daté. Le JSON contient la durée et les événements [millisecondes, note, vélocité]. Sauver la prise crée une copie à l’emplacement choisi. Ouvrir une prise puis Lecture rejoue ce JSON avec le mapping actuel.

Exporter MIDI crée un fichier .mid avec les notes entrantes avant mapping et filtre, sur le canal MIDI de sortie (10 par défaut). Le tempo de référence de 120 BPM conserve le timing en millisecondes. Les notes durent 60 ms au maximum. Les commandes de mapping restent indépendantes.
