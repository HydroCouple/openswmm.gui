# Scenario management fixture

`mockup_fixture.h` builds the project that the scenario management mockups (screens 01 to 04) show.
It starts from `examples/site_drainage/site_drainage_model.inp` and uses the engine's scenario API
(`swmm_scn_*`, through `openswmmvis::history::engine`) plus SWMMVis's way of running a model
(`swmm_engine_set_run_writers`).

`test_scenario_conformance` runs the script on every run and writes the projects to
`tests/output/scenario_conformance/fixture/`:

- `main/site_drainage_model.gpkg` is the project for screens 01 to 03.
- `patch/site_drainage_model.gpkg` and `patch/upsize-trunk.swmmpatch` are for screen 04.

No built project is kept here: each one would hold its runs and go stale when the engine's schema
changes. Run the test to get a fresh project.

## History

| Revision | Scenario | Message | Edit | Run |
| --- | --- | --- | --- | --- |
| R1 | Baseline | Imported site_drainage_model.inp | Junction depths pinned (see below) | |
| R2 | Baseline | Fixed outfall invert | O1 invert 4962 to 4961.5 | Run A |
| R3 | Baseline | Calibrated roughness | C1 roughness 0.05 to 0.045; milestone "Permit submittal" | Run B |
| R4 | Alt A (from R2), "upsized trunk" | Upsize C4 and C5 to 3.5 ft | C4 and C5 depth 3 to 3.5 ft | |
| R5 | Alt A | Relief storage at J8 | J8 ponded area 0 to 2000 ft² | Run C |
| R6 | Alt B (from R3), "green infrastructure" | Bioretention on S3 and S5 | S3 39.5 to 30 % impervious, S5 87.7 to 75 %; J4 invert 4971 to 4970; J7 moved | |
| R7 | Alt A (screen 04 copy only) | Reroute J3 into J5 and upsize C6 | the working copy below, committed | |

The author is "Ada Modeler". R6 was made by the agent session `openswmm.mcp`, so SWMMVis shows it
as "openswmm.mcp for Ada Modeler".

The working copy is on Alt A, based on R5, and has five uncommitted changes. Each change has a
journal entry; C12 has two, so there are six in all.

| Mockup | Model | Change |
| --- | --- | --- |
| C12, J9 to J4, 1.5 ft circular, 186 ft | C12, J3 to J5, 1.5 ft circular, 231 ft | added |
| C3, J9 to J3, 1.25 ft circular, 142 ft | C3, J3 to J4, 2.25 ft circular, 109 ft (and its `[TAGS]` line) | removed |
| C6 diameter 2.5 to 3.0 ft, roughness 0.013 to 0.012 | C6 (trapezoidal) depth 3 to 3.5 ft, roughness 0.05 to 0.04 | modified |
| J4 invert 4969.0 to 4968.5 | J4 invert 4971 to 4970.5 | modified |
| J7 at (1012.4, 707.9) moved to (1034.6, 721.3) | J7 at (831.398, 709.035) moved to (853.598, 722.435), the same (+22.2, +13.4) ft | moved |
| Outfall | O1 | |
| Run A, B, C | Run A on R2, Run B on R3, Run C on R5 | |
| Caleb Buahin | Ada Modeler | author |
| ExampleCity.gpkg (screen 04) | site_drainage_model.gpkg | patch source |
| Alt B has J4 at 4968.0 ft | Alt B has J4 at 4970 ft (R6) | screen 04 conflict |

Some mockup content does not fit the real model, so the fixture differs:

- **C12 and C3.** The model's C3 runs from J3 to J4. Removing it would leave J3, which drains S3,
  with no outlet. So C12 reroutes J3 into J5 instead of joining J9 to J4.
- **C6.** C6 is a trapezoidal channel, so it has a depth rather than a diameter. Moving J7 also
  moves C6's end, so C6 has a geometry change on top of its two fields.
- **R4.** C4 and C5 are 3 ft trapezoidal swales, so "upsize to 30 in" becomes 3.5 ft.
- **Pinned junction depths.** R1 pins each junction's maximum depth to the value the engine would
  otherwise work out from its tallest link. Without this, removing C3 would change J3's and J4's
  depths. The depths are J1 3, J2 1, J3 2.25, J4 4, J5 4, J6 4, J7 4, J8 4, J9 3, J10 3 and J11 5.
  J7 gets 4 ft rather than 3 so that C6 at 3.5 ft does not raise J7's depth in the working copy.
- **Extra row.** The working copy also changes the `[TAGS]` section, because C3's tag goes with it.
  The Changes table lists that section as a row of its own.
