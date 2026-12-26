# Status bar example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Status Bar** ribbon tab
has **Count** and **Clear**. Count shows "Counted 1", then "Counted 2" and so on, in one item at the
right of the status bar, before the application's own widgets; its tooltip gives the time of the
last count. Clear takes the item away. The item also goes when the extension stops.

Items carry text and a tooltip only, shown as written (never as rich text). A host without the
capability (before SDK 1.13) has no `IStatusBarItems`, and the example says so in Output.
