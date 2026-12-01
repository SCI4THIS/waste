# PlantUML

PlantUML is pinned in `src/aux/java/sources.json`. Build from the staged,
read-only source checkout and keep all Gradle output under `build/`.

```sh
make -C src/aux plantuml-source
make -C src/aux plantuml
make -C src/aux install-plantuml
make -C src/aux test-plantuml-runtime
make -C src/aux test-plantuml-activity-render
make -C src/aux test-plantuml-activity-browser
make -C src/aux test-plantuml-class-render
make -C src/aux test-plantuml-graphviz-class-render
make -C src/aux test-plantuml-class-browser
make -C src/aux test-plantuml-graphviz-class-browser
```

`install-plantuml` copies the self-contained JAR, GPL notice and
`/usr/bin/plantuml` wrapper into the canonical VFS. The native acceptance
checks sequence SVG output through both the Java API and the installed command.
The runtime test needs the boot JDK selected by `java-audit`.

The Java API and installed `-pipe` command render sequence diagrams in native
WASTE; the offline browser command also renders the same sequence fixture.
The activity fixture includes U+1F4A3 (💣), absent from the primary Noto Sans
face. `test-plantuml-activity-render` checks that WASTE AWT selects the glyph
from the configured Noto Sans Symbols 2 fallback face, then renders the label
through PlantUML and compares host/WASTE SVG output. The browser target checks
the same label in the actual offline page.
The installed Java runtime passes PlantUML's `-testdot` check, and a Java
subprocess probe passes DOT input, SVG output and timed child wait against the
installed Graphviz command. `test-plantuml-class-render` stages a compact,
build-only VFS and exercises the Smetana class fixture in the native runner;
`test-plantuml-class-browser` builds the same VFS into the standalone `file://`
Bash page and checks the SVG's Unicode labels. Both tests leave the canonical
full Java image in place. The Graphviz class targets exercise PlantUML's actual
dot-backed class layout with the same Unicode fixture; the browser test also
checks offline `file://` operation. See `docs/active-java.md` for remaining
diagram acceptance boundaries.
