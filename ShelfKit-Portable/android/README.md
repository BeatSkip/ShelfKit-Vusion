# ShelfKit Portable, the Android app

Finds nearby tags, and sends them a sign (a message in large letters, with presets) or a photo.
Photos can also be shared to it from other apps. Android 9 (API 28) and newer.

## Build and install

Needs the Android SDK with platform 36 and JDK 17 or newer (Android Studio has both). Open this
folder in Android Studio, or:

```sh
export JAVA_HOME="C:/Program Files/Android/Android Studio/jbr"
./gradlew assembleDebug        # app/build/outputs/apk/debug/app-debug.apk
./gradlew installDebug         # onto a phone with USB debugging
./gradlew testDebugUnitTest    # the encoder and protocol tests
```

On the command line Gradle finds the SDK through `ANDROID_HOME` or a `local.properties` file with
`sdk.dir=...` (not in git).

## Without a tag

```sh
pip install "bumble[android]" pillow
python ShelfKit-Portable/tools/fake_tag.py --out some/folder
```

With the emulator running, this pretends to be `Ganymede-6C87` and saves every picture it gets.

## Code

| | |
|---|---|
| `core/` | Plain Kotlin: colours and dithering, compression, messages. The compressor gives the same bytes as the server's; the tests compare them with files from `tools/make_vectors.py` |
| `ble/` | Scanning, and one connection to one tag |
| `ui/` | The screen, and drawing signs and photos at 800×480 |
| `PortableViewModel.kt` | State, and the steps of sending |

The app connects only while it sends, so the tag can go back to its hub.
For another tag type, add its name in `Protocol.kt` (`boardName`) and its screen to `Panel.kt`; the app
refuses a screen it cannot draw for.
