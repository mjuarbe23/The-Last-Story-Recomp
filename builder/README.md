# v0.1.1 local source builder

The source repository requires the already verified local dependency kit and
SDK. This is not a game download or a bundled setup. See the root
[installation and upgrade guide](../INSTALLATION.md).

The full setup's builder stages its pinned reader/AES/RVZ dependencies
together for ISO/WBFS input, locally compiles the baseline OpenGL and
frozen 6R Vulkan candidate, and validates both DLL slots. The privately
supplied reader files are not checked into this source tree. The source
manifest and candidate manifest must remain exact; never install or
extract game data into the source repository.
