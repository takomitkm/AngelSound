# SAF fault provider

A deliberately broken Storage Access Framework provider for testing how
AngelSound behaves when a recordings folder misbehaves. It is a test tool, not
part of the app, and is built on demand only.

## Build

```sh
# needs an Android SDK with platform 35
export ANDROID_HOME=/path/to/sdk
tools/saf-fault-provider/build.sh
# -> tools/saf-fault-provider/build/saf-fault-provider-debug.apk
```

Or trigger the `SAF fault provider` workflow on GitHub and download the
artifact.

## Use

```sh
adb install -r tools/saf-fault-provider/build/saf-fault-provider-debug.apk
# In AngelSound: Folder -> "SAF Faults" -> use this folder
# Switch the injected fault:
adb shell am start -a moe.aimo.saffault.SET -e fault write_throw
```

Faults: `none`, `create_null`, `write_short`, `write_throw`, `delete_throw`,
`list_throw`, `read_throw`.

## What each fault checks

| Fault | Expected app behaviour |
|---|---|
| `none` | normal save/list/play/delete (control run) |
| `create_null` | save reports failure, no take added, staged file kept |
| `write_short` | save reports failure (close sees a short file), no take added |
| `write_throw` | save reports failure, the incomplete document is removed |
| `delete_throw` | delete reports failure, the take stays in the list |
| `list_throw` | the list shows an error, the app does not crash |
| `read_throw` | play reports failure, the app does not crash |
