# AI example

Build against installed SDK 1.15 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. Connect a provider under
**Preferences > AI providers**, then open the **AI example** panel, choose the connection, type a
question and press **Ask**. The reply appears as it is written; **Stop** ends it.

The example offers the model one tool, `open_models`, which lists the names of the open models. When
the model calls it, the example runs it, sends the result back and shows the answer that follows.

The extension never sees a key. Your provider charges for each question, and the question, the
earlier turns and the tool's result are sent to the provider you chose.
