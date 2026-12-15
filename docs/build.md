# Build Midi&lt;-&gt;Osc

Use Git, CMake 3.21 or later, Ninja, a C++20 compiler and Qt 6.4 or later with Widgets and Network. The pxs-qt submodule brings in pxs-core and RtMidi.

## macOS and Linux

On macOS, put Qt 6's qmake and macdeployqt on your PATH. On Debian 12 or 64-bit Raspberry Pi OS, install the following packages.

    sudo apt install build-essential git cmake ninja-build qt6-base-dev libqt6opengl6-dev libasound2-dev

Clone the repository with its dependencies and run the build script.

    git clone --recursive https://github.com/PixelStereo/OSC---MIDI.git
    cd OSC---MIDI
    ./build.sh

The script shows five stages, runs the tests and opens the application on success. Use `./build.sh --no-open` or `--no-run` to skip launching it. CI skips this automatically. On a low-memory Raspberry Pi, try `JOBS=2 ./build.sh`.

The output is `build/release/Midi<->Osc.app` on macOS and `build/release/Midi-Osc` on Linux. If your path contains angle brackets, the script keeps intermediate CMake files in your user cache. On macOS this is `~/Library/Caches/Midi-Osc`.

For the full virtual MIDI and 30-second recording test on macOS, run the following command.

    'build/release/Midi<->Osc.app/Contents/MacOS/Midi-Osc' --self-test --full

## Windows

Clone the repository with submodules as above. Open a Visual Studio 2022 developer prompt. Add the Qt MSVC directory to CMAKE_PREFIX_PATH and its bin directory to PATH.

    cmake -S . -B build -A x64
    cmake --build build --config Release --target DrumBridge
    ctest --test-dir build -C Release --output-on-failure
    windeployqt --release build/Release/Midi-Osc.exe

## Releases

GitHub Actions runs the workflow on pull requests and pushes to main. Pushing a version tag such as `v1.0.1` triggers publication after all five packages pass validation. The shared PixelStereo workflow then updates the README download links and VERSION. macOS builds use ad hoc signing and are not notarized.
