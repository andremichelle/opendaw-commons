# openDAW Commons has moved

Scripts, plugins and presets for [openDAW](https://opendaw.studio) are now shared on the
[openDAW Community](https://opendaw.community). This repository is closed and takes no more contributions.

**Everything published from here keeps working.** Projects that use a script, a plugin or a preset from the Commons open
and play as before. The files stay online.

## Share your work

Publish on the [openDAW Community](https://opendaw.community), without a pull request. Its manuals show how:

1. [Create a plugin](https://opendaw.community/manuals/create-a-plugin), its section "Share it" is for WebCLAPs too
2. [Share a script](https://opendaw.community/manuals/share-a-script)
3. [Share a preset](https://opendaw.community/manuals/share-a-preset)

## What became of the content

1. openDAW's own scripts and its plugins Glitchfest, ProTracker and Xenon are on the Community, published by
   [@opendaw](https://opendaw.community/@opendaw).
2. From openDAW 1.2 on, scripts and plugins by other authors no longer show up in the Studio. They were not published again in
   anyone's name: if you made one, you can share it on the Community yourself.
3. The presets are still in the Studio.

## What is in this repository

The sources stay here to read and to reuse under their licenses.

```
scripts/<target>/<slug>/             meta.json, script.ts or script.js
wclaps/<slug>/                       meta.json, source/
presets/<folder>/<slug>/             meta.json, preset.odp
schemas/                             JSON schemas for every meta.json
```

## License

Everything in this repo is [CC0 1.0](LICENSE), except WebCLAP source code, which may use any OSI approved
license, and presets, which are CC0 or [CC-BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) as their
`meta.json` says. Sounds a WebCLAP ships are always CC0.
