<p align="center"><img src="assets/midi-osc.png" width="92" alt=""></p>
<h1 align="center">Midi&lt;-&gt;Osc</h1>
<p align="center"><strong>Joue sur tes pads. Déclenche un son, une lumière ou un visuel.</strong><br>
Un compagnon pour Interface-Z qui transforme les notes OSC en MIDI ou en messages OSC nommés.</p>

<p align="center">
<a href="https://github.com/PixelStereo/OSC---MIDI/actions/workflows/release.yml"><img alt="Compilation et tests" src="https://github.com/PixelStereo/OSC---MIDI/actions/workflows/release.yml/badge.svg"></a>
<a href="LICENSE"><img alt="AGPL v3" src="https://img.shields.io/badge/licence-AGPL--3.0-474747"></a>
</p>

<!-- release-downloads:start -->
[**Téléchargements**](https://github.com/PixelStereo/OSC---MIDI/releases) · macOS Intel et Apple Silicon · Windows x64 · Linux x64 · Raspberry Pi 64 bits

Les liens directs apparaîtront ici à la première publication complète.
<!-- release-downloads:end -->

[Première frappe](#première-frappe) · [Enregistrer](#enregistrer-et-rejouer) · [Compiler](docs/build.md)

![Midi&lt;-&gt;Osc avec cinq notes actives sur les seize lignes du kit](docs/drumbridge.png)

## Première frappe

1. Dans ton émetteur OSC, choisis l’adresse IP de l’ordinateur qui exécute Midi&lt;-&gt;Osc et le port UDP **3002**. Sur la même machine, utilise **127.0.0.1**. Ferme le patch Max s’il occupe déjà ce port.
2. Vérifie le canal d’entrée **9**. L’application compare directement le nombre reçu. Les ports de la capture sont ceux de la démonstration.
3. Choisis une sortie. En **OSC**, indique l’IP et le port du logiciel cible, par défaut `127.0.0.1:1234`. En **MIDI**, choisis un port disponible et un canal, par défaut le **10**. Sur macOS et Linux, tu peux sélectionner le port virtuel Midi&lt;-&gt;Osc dans ton séquenceur. Sous Windows, sélectionne une sortie MIDI existante.
4. Maintiens **Test** sur la ligne du kick, puis relâche. Tu dois voir la vélocité passer de 100 à 0.

### Un canal MIDI par ligne

Choisis un **Canal MIDI** de 1 à 16 pour chaque note. **Global** reprend le canal de sortie général, initialement 10. Par exemple, garde le kick sur le canal 10 et envoie la caisse claire sur le canal 2. Le mapping mémorise ces choix. Si tu changes le canal pendant une note, son relâchement reste sur le canal de départ.

### Un pad, une ligne

| Entrée OSC | Sortie OSC | Sortie MIDI |
|---|---|---|
| `/OSCNOTEON 9 36 105` | `/kick 105` | Note On · 36 · 105 |
| `/OSCNOTEOF 9 36 42` | `/kick 0` | Note Off · 36 · 42 |

La jauge conserve la dernière vélocité. Le relâchement arrive avec `/OSCNOTEOF` (vélocité facultative) ou un Note On de vélocité zéro. Aucun délai ne coupe la note. Si l’émetteur envoie seulement les Note On ou si une prise s’arrête avant le relâchement, utilise **Relâcher les notes** avant de changer de destination.

- **Learn** affecte la prochaine frappe à la ligne sélectionnée.
- **Filtrer les répétitions** ignore les Note On identiques consécutifs par ligne. Laisse-le désactivé pour les roulements.
- **Exporter le mapping** conserve les affectations.

## Enregistrer et rejouer

Coche **Boucle** puis clique sur **Lecture** pour répéter la prise entière, silences compris. Décoche **Boucle** pour terminer le tour en cours ou clique sur **Stop** pour arrêter immédiatement.

Clique sur **REC**, joue, puis clique sur **Stop**. Après 30 secondes, la prise s’arrête automatiquement. Chaque prise non vide est sauvegardée dans le dossier **Documents → DrumBridge → Recordings**.

| Commande | Résultat |
|---|---|
| Sauver la prise | Copie JSON à l’emplacement choisi |
| Ouvrir une prise puis Lecture | Rejoue les notes avec leur timing et le mapping actuel |
| Exporter MIDI | Fichier .mid pour ton séquenceur, notes de sortie et canaux du mapping actuel, notes non affectées sur le canal global |

L’entrée live reste active pendant la lecture. L’export MIDI conserve les relâchements reçus. Les anciennes prises sans Note Off ne contiennent aucune durée de note.

[Compilation et publication](docs/build.md) · [Formats OSC et évolutions envisagées](docs/routing.md) · [Signaler un problème](https://github.com/PixelStereo/OSC---MIDI/issues)
