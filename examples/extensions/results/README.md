# Results example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Results example** panel
appears in the View menu. Its button:

1. runs a snapshot of the active model without prompts and without results on the map
   (`IModelRuns::startRun` with `attachResults = false`), as the runs example does;
2. when the run finishes, attaches its binary output to the model's map with
   `IResultsAttachment::attachResults` and finds the attached file in
   `IViewEvents::viewSnapshot().results`;
3. opens a cursor on the output with `IResultsReader::openResults` on a `runJob()` worker and
   reads every link's flow series to find the largest flow, naming the variable with
   `IResultsCursor::variableLabel`.

A cursor owns its own reader of the file, so it can be used on a worker while the map plays the
same results. Its keys are the keys `IPlotService::variables()` returns, and `variableLabel` gives
the label it returns for each, without the GUI thread or an open model.

The status label exposes `runState` (`running`, `refused`, `attached`, `read`, `failed`),
`layerSessionId`, `inSnapshot`, `readOnWorker`, `periods`, `variableLabel`, `peakLink` and
`peakFlow` as
properties for independent acceptance tests.
