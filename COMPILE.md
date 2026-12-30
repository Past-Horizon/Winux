Build Linux Debug and Release:

```sh
sudo apt-get install libx11-dev libxi-dev libxtst-dev xvfb

cmake --preset linux-debug
cmake --build WinuxBuild/Linux/Debug --parallel

cmake --preset linux-release
cmake --build WinuxBuild/Linux/Release --parallel
```

Linux input integration tests require an X server. Run the suite under Xvfb:

```sh
xvfb-run --auto-servernum ctest --test-dir WinuxBuild/Linux/Debug -C Debug --output-on-failure
```

Cross-compile Windows x64 with MinGW-w64 (requires the `x86_64-w64-mingw32`
compiler tools):

```sh
cmake --preset mingw-x64-debug
cmake --build WinuxBuild/Windows/Debug --parallel

cmake --preset mingw-x64-release
cmake --build WinuxBuild/Windows/Release --parallel
```