# Wine9x integration status

The intended XP x86 runtime source is `submodules/wine9x`. It includes XP
switcher DLL targets and the shared WineD3D implementation. Its build is
32-bit only, so it cannot replace the native x64 WineD3D runtime used by XP
x64 applications.

The patches currently kept in this directory were written for the former
standalone Wine 1.7.55 checkout and do not apply directly to Wine9x's source
layout. In particular, do not treat them as Wine9x patches or use them in a
Wine9x build until they are ported and checked against that module.

The active XP build still uses the standalone Wine source for both
architectures. Replacing it with Wine9x is incomplete; preserving x64 runtime
coverage requires either a matching x64 Wine9x port or a deliberate decision
to drop native x64 D3D runtime support.
