# Board installation packages

Each versioned ZIP contains a complete Nexys A7-100T QSPI image, its matched
firmware/debug artifacts, a standalone programming script, and SHA-256 checksums.
Vivado 2025.2 with Artix-7 support is sufficient to install a prebuilt package;
Vitis, synthesis and a source build are not required on the demonstration PC.

Download [v0.2.0 ZIP](nexys-a7-resident-model-v0.2.0.zip) and its
[SHA-256 file](nexys-a7-resident-model-v0.2.0.zip.sha256).

Download the ZIP and its adjacent `.sha256` file from the same Git tag, verify
the archive with `sha256sum -c FILE.zip.sha256`, then extract it and follow its
`README.md`. See [installation instructions](INSTALL.md) for the complete steps.

The v0.2.0 package uses ABI 0.2 resident model RAM and prepares weights/biases
before HTTP starts. The first and subsequent normal requests reuse the model.
The [implementation notes](../hardware/accelerator/docs/resident_model.md)
separate numerical/RTL verification from measured physical board performance.

ZIPs are explicitly tracked release artifacts; generated workspaces and loose
bitstreams/ELFs/MCS files remain excluded from the source tree.
