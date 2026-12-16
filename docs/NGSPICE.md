# ngspice backend

Desktop builds load libngspice at runtime. You can build ProtoVirtuo without ngspice headers or import libraries. The backend checks `DE_NGSPICE_LIB` first, then looks for a DLL beside the executable. Finally, it tries the system library name (`ngspice.dll`, `libngspice.so.0`, or `libngspice.dylib`).

If the shared library is missing, the self-test prints `SPICE: SKIP`. The CLI exits with a nonzero status and explains how to set `DE_NGSPICE_LIB`.

These examples run transient, AC and DC analyses, respectively.

```text
ProtoVirtuo --spice-run circuit.dez --tran 1m 50m --out result.csv
ProtoVirtuo --spice-run circuit.dez --ac 10 1Meg 10 --source battery
ProtoVirtuo --spice-run circuit.dez --dc battery 0 5 0.1
```

You can use the SI suffixes `p`, `n`, `u`, `m`, `k`, `M` and `G`. In the CSV output, the first column is `scale`. Each subsequent column contains an ngspice vector.

The backend does not model digital outputs or programmed Arduino behaviour. It rejects `externalDigital=true` to avoid silently driving every external voltage source at zero. Numeric self-tests leave this option off.

The backend runs `ngSpice_Command("run")` synchronously. A process mutex allows only one run at a time. If the official `sharedspice.h` callbacks return no data, the backend reads vectors through `ngSpice_CurPlot`, `ngSpice_AllVecs` and `ngGet_Vec_Info`. The last function reuses one structure, so the backend copies each vector immediately. Keeping the pointers caused every vector to report the scale.

`--spice-xcheck` compares fixture results with the real-time engine. Linux CI installs `libngspice0`, runs the comparison and checks the report with `tools/check_xcheck.py`.

For local verification, ngspice 47 was downloaded from <https://sourceforge.net/projects/ngspice/files/ng-spice-rework/47/ngspice-47_dll_64.7z/download> into an ignored `build-spice-c/ngspice` directory. The DLL also needs the package's `libomp140.x86_64.dll`, `sndfile.dll`, `samplerate.dll`, and `spinit`/model files.

| File | SHA-256 |
| --- | --- |
| Archive | `5BF5EEC7DB989F74849CDB32F7DF62693F4F149CCEEEBCBD222EB35C2BB821EB` |
| Extracted `ngspice.dll` | `0AD7C4CE9794EFAEFED12552A077DE63FC021FE2C98C164831E8BB92D3D72D9E` |
