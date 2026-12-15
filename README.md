# DrumBridge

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
REC capture jusqu’à 30 secondes de notes et vélocités OSC du canal sélectionné, avant mapping et filtre. Stop termine la prise ou arrête la lecture. Lecture rejoue les événements avec leur timing et les réglages actuels. L’entrée live reste active. Une seule prise en mémoire, remplacée à la prochaine prise non vide et perdue en quittant. Les boutons Test et les fichiers JSON ne concernent pas l’enregistrement.
