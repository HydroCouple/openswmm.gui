# Engine example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture. Nothing else is
needed: the SDK carries the engine's public C headers and a link stub.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Engine example** panel
appears in the View menu. Its button:

1. reads the node and link counts and the first node's invert elevation of the active model
   through a read lease (`IModelInstance::acquireLease`), on the GUI thread, and releases the
   lease;
2. writes a snapshot of the model (`IModelInstance::snapshot`);
3. on an extension job (`ExtensionHost::runJob`), creates a private engine, opens the snapshot,
   steps it to the end, writes `<snapshot>.engine-example.rpt` and `.out` beside it, and destroys
   the engine.

`openswmmvis_add_extension(... REQUIRES_ENGINE_ABI)` fails at configure time when the SDK's engine
headers do not match the engine ABI recorded in its `sdk-manifest.json`, and links
`OpenSWMMVis::Engine`. That target references the engine by its library name only, so the module
binds to the engine image SWMMVis has already loaded. Do not link another engine library, copy one
beside the module, or rewrite the reference to a path: a second engine image would load, with its
own copy of every engine global.

The status label exposes `engineAbiTag`, `leaseNodes`, `leaseLinks`, `leaseFirstNodeInvert`,
`privateState`, `privateSteps` and `privateOutput` as properties for independent acceptance tests.
