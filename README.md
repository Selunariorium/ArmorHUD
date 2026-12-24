# ArmorHUD (standalone)

LeviLauncher Android mod, arm64-v8a. Built from the LeviLauncher mod template and BedrockTools' ArmorHUD (MIT).

## Build on GitHub
Push these files to a repository (keep the `.github` folder), open **Actions**, and download the `armorhud` artifact.

## Build locally
Needs CMake 3.22+, Ninja, PowerShell and NDK 28.2.13676358, with `ANDROID_HOME` set.

    ./scripts/package.ps1 -Abi arm64-v8a

## Use
Import the `.levipack` into LeviLauncher and switch ArmorHUD on in the mod menu.
Turn off BedrockTools' ArmorHUD if both are installed.
Dimz textures load from your installed Dimz resource pack; none are included.
