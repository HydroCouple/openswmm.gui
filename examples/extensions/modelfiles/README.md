# Model files example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Model Files** ribbon tab
has **Open Model File**. It picks a file and opens it with `IModelFiles`, as File > Open would: a
model that is already open comes to the front, and loading finishes after the call returns. Output
says "Opening …", or why the file was not opened: not an existing file, or a file the application
does not open as a model or project.

A host without the capability (before SDK 1.13) has no `IModelFiles`, and the example says so.
