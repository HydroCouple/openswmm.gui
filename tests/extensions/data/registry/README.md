# Registry index fixture

`index.json` is a copy of the HydroCouple registry's published index (the six core engine
plugins, index sequence 1798245340) with three listings added for the tests. The added
listings have identifiers that begin `org.example.` and are not real plugins:

- `org.example.swmmvis.contours`: a Verified SWMMVis extension with files for three platforms.
- `org.example.skills.calibration`: a Community skill whose name, description and author
  contain markup, and whose project page and citation are not secure addresses. The tests
  use it to show that listing text is displayed as text and that only `https` links are made.
- `org.example.coupling.river`: a Community listing with two parts, one installed with pip.

No test requests this file, or anything else, over the network. The tests read it from disk
and serve it through a stand-in for the network manager that counts the requests it is given.
What the tests write (settings, the kept copy of the catalogue, a log of the requests seen
and screenshots) goes to `tests/output/registry/`.
