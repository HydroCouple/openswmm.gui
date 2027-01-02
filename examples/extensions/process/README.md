# Child process network example

Build against installed SDK 1.13 with matching Qt, compiler ABI and architecture.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="<installed-sdk>;<matching-qt>"
cmake --build build --config Release
```

Add the module directory to the GUI extension paths and restart. The **Process** ribbon tab has
**Child Process Network**. It asks `IProcessNetworkSettings` how a child process should reach
`https://pypi.org/simple/` and prints the environment it would give that process:

- offline (the user's switch), or a URL `INetworkPolicy::allowed()` refuses: `PIP_NO_INDEX=1`, so
  the process installs from local files only;
- a proxy: `HTTP_PROXY` and `HTTPS_PROXY` for an HTTP proxy, `ALL_PROXY` for a SOCKS5 proxy.

A host without the capability (before SDK 1.13) leaves the process environment as it is, and the
example says so. Credentials are never returned; a proxy that needs them still asks for them.
