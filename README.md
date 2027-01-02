## john gleep web port

![](screenshot.png)

see [godot web port template](https://github.com/degloved-net/godot-web-port-template) for how to build. use godot 4.6.1 and the `JohnGleep.pck` from the steam version

the ball physics are in `extension` and come ready built, `sh scripts/build-extension.sh` builds them again (needs cmake, ninja and python3)

`build.sh` makes `build/john-gleep.html` and the smaller `build/john-gleep-lite.html`, which has no sound. both open straight from disk

`build/web` and `build/web-lite` are the same builds as folders for a server

on debian/ubuntu: `sudo apt install curl git patch ffmpeg jq nodejs rsync`
