# Run participant example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The example registers an idle
`IRunParticipant` for every model as it becomes ready. Each native run of that model then calls
it on the run's thread before and after its steps; the participant only counts them. When the run
ends, it posts the count to the GUI thread, which writes it to this extension's Output:

```text
Run participant example: 181 steps over 3600 s (Succeeded).
```

A model that runs in a separate process (the legacy SWMM 5 engine, or a component run) cannot
take participants; the example writes the refusal instead. The participant never calls the SDK
on the run's thread: it posts with `QMetaObject::invokeMethod(…, Qt::QueuedConnection)`.
