# Mesa9x bundled Mesa integration delta

`0001-bundled-mesa-nouveau-nine-integration.patch` records the project changes
that were present in the dirty `mesa-25.1.x` tree when the Mesa9x consolidation
was inspected. It is rooted at the Mesa9x repository root and applies to its
`mesa-25.1.x/` directory. Keeping this delta here preserves the work without
requiring edits to the Mesa9x submodule.

This patch does not replace the XP OpenGL ICD patch series. That series was
written against the standalone Mesa 25.1.6 checkout and several hunks conflict
with Mesa9x's bundled tree. The bundled Nouveau WGL build still needs those
differences resolved before the standalone Mesa submodule can be retired.
