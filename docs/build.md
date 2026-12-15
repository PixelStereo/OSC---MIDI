# Compiler Midi&lt;-&gt;Osc

Git, CMake 3.21+, Ninja, C++20 et Qt 6.4+ avec Widgets et Network. Le sous-module pxs-qt fournit pxs-core et RtMidi. Le dépôt ne dépend pas d’autres dossiers installés à côté.

Sur Debian 12 ou Raspberry Pi OS 64 bits, installer build-essential, git, cmake, ninja-build, qt6-base-dev, libqt6opengl6-dev et libasound2-dev. Sur macOS, ajouter qmake et macdeployqt de Qt 6 au PATH.

    git clone --recursive https://github.com/PixelStereo/OSC---MIDI.git
    cd OSC---MIDI
    ./build.sh

Le script affiche cinq étapes et ouvre l’application en cas de succès. Utiliser `./build.sh --no-open` ou `--no-run` pour compiler sans lancement. En CI, le lancement est automatiquement désactivé.

Le script lance les tests puis produit `build/release/Midi<->Osc.app` ou `build/release/Midi-Osc`. Utiliser JOBS=2 sur un Pi à mémoire limitée. Pour tester le MIDI virtuel sur Mac, lancer `'build/release/Midi<->Osc.app/Contents/MacOS/Midi-Osc' --self-test --full`.

Sous Windows, ouvrir une invite Visual Studio 2022 avec le répertoire Qt MSVC dans CMAKE_PREFIX_PATH et ses binaires dans PATH.

    cmake -S . -B build -A x64
    cmake --build build --config Release --target DrumBridge
    ctest --test-dir build -C Release --output-on-failure
    windeployqt --release build/Release/Midi-Osc.exe

## Publication

Le workflow release.yml teste les PR et main. Un tag vMAJEUR.MINEUR.CORRECTIF déclenche la publication après validation des cinq paquets. Le workflow partagé de PixelStereo actualise ensuite les liens de téléchargement et VERSION. Les archives macOS sont signées localement et ne sont pas notariées.

Si le chemin contient des chevrons, ./build.sh place les fichiers de travail CMake dans le cache utilisateur (~/Library/Caches/Midi-Osc sur macOS). Le chemin de sortie reste inchangé.
