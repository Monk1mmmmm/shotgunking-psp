Shotgun King on PSP via a reimplemented Sugar runtime. **No game files are included**: you need your own copy of *Shotgun King: The Final Checkmate* (Steam). Build the memory-stick folder with `tools/prepare_game.py` and `tools/package_psp.py` from this tag's source, or with the browser converter in `web/` (see README).

The attached zip has only the engine `EBOOT.PBP`, built from this tag (abcdef1); put it at `build/psp/EBOOT.PBP` to skip compiling. It does not replace a full game folder: use it with a folder built by `package_psp.py` from this tag.

### Changes since vtest-local
