# DragonGlass

A Fallout 4 VR dialogue interface built on RPS UI Framework: each conversation has a panel in the world beside its NPC, and you keep moving, turning and holding your weapon while you talk.

**DragonGlass is a personal mod.** The author will not release it on Nexus Mods, so do not expect it there: what is in this repository is all that is provided. It has no packaged release and no support, and you build and use it at your own risk. You may use its code in your own mods. You may not release it, or bundle it into your own mod, mod list or pack, without the author's explicit permission. See [License](#license).

## Requirements

Fallout 4 VR 1.2.72.0, F4SEVR and [RPS UI Framework](https://github.com/brunocatani/RPS_UI_Framework).

The log is `Documents\My Games\Fallout4VR\F4SE\DragonGlass.log`.

## Building from source

There is no packaged release. [AGENTS.md](AGENTS.md) describes what the mod does, its source and what the build needs.

```powershell
cmake --preset custom-fast
cmake --build build-fast --config Release
```

## License

[Personal Mod License](LICENSE): the GNU GPL v3's terms with two added rules. In short:

- You may read, build, run and change DragonGlass for yourself.
- You may copy parts of its code into a different mod of your own. Those parts are then under the GNU GPL v3.
- You may not release DragonGlass, a build of it or a renamed or repackaged version of it, on Nexus Mods or any other mod site, mod list, collection or pack, without the author's explicit permission.
- You may not bundle it into your own mod, mod list or pack without that permission. Name it as a requirement and link to this repository.

The license text decides; this summary does not replace it.
