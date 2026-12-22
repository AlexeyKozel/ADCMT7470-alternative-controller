# Contributing

Use English for public documentation, UI strings and tests. Include the relevant source revision, board variant, tool versions and commands. Separate model results, measured behaviour and hypotheses. Remove device identities, credentials, private paths and vendor files from submissions.

Run from the root with Python 3.11 or newer. The SPI test uses Bash and GCC. REUSE is a separate tool from [reuse.software](https://reuse.software/).

```sh
python3 -B tools/scpi_spec.py --check-docs
python3 -B tools/test_s9_owner.py
bash tools/test_panel_spi.sh
reuse lint
python3 -B tools/replay_metrology.py
```

Edit the SCPI catalogue and English strings together. Run `python3 -B tools/scpi_spec.py --write-docs` and review examples. Use the licence of the affected component and update REUSE.toml for new paths. Do not include generated vendor products or device-specific files. Report the exact scope of any bench tests.

For a [measurement study](docs/observations.md), state the question, the predicted result, the switching history, the denominator for every ppm value and what remained unexplained. Include negative controls and specify which observations were used to select a correction. Keep numerical data and the script that renders figures together.
