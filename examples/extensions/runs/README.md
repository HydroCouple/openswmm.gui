# Runs example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Runs example** panel
appears in the View menu. Its button:

1. writes a snapshot of the active model (`IModelInstance::snapshot`);
2. runs the snapshot through the native run controller with `IModelRuns::startRun`, without
   prompts (`interactive = false`) and without results on the map (`attachResults = false`),
   writing the report and binary output to `<snapshot stem>.runs-example/` beside the snapshot;
3. when `IActivityEvents` reports the attempt finished, reads the files it wrote with
   `IModelRuns::runArtifacts`.

A refused run shows the refusal text: for example, a run whose output files already exist is
refused rather than overwritten. Cancel a run with `IActivityControls::cancelOperation` and the
UUID `startRun` returned. A main window runs one extension-started run at a time.

The status label exposes `runId`, `runState` (`running`, `refused`, `succeeded`, `failed`,
`cancelled`), `artifactsComplete`, `filesWritten`, `reportPath` and `outputPath` as properties
for independent acceptance tests.
