Macro NC repair (UE 5.5 / DX12 / SM6)

Data handling
- Accepts the supplied [time,layer,south_north,west_east] variables and matching 2D latitude/longitude.
- PM25 aliases include pm2_5 and PM2.5. Matching is case-insensitive; unknown variables fail explicitly.
- CO retains mg/m3; other pollutant units are read from NC. NO is [time,y,x] and stays one layer.
- Splits each source cell into two triangles; interpolates to a 501x414 regular longitude/latitude grid.
- No extrapolation outside source triangles. Missing contributing vertices invalidate the target sample.
- Source NC files are never changed. This is interpolation, not a lossless copy of the source grid.
- _FillValue/missing_value/nonfinite and valid-range attributes are checked before scale/offset decoding.
- The UE reader uses a read-only memory file to handle Chinese paths reliably; its compressed file image
  is released after loading. Loading temporarily uses an additional 333/380 MB for these inputs.

Time controls on JxWindFieldActor
- CurrentTime is ISO UTC with a Z suffix. The data spans 2025-12-12T14:00:00Z..23:00:00Z.
- TimeSpeed now means simulation seconds per real second; 3600 plays one data-hour per real second.
  Existing serialized actors may retain 1: change it to 3600 for accelerated playback.
- bDataPlaying pauses playback; bLoopData controls looping. SetMacroTimeUnixSeconds seeks by UTC epoch seconds.
- Both volume textures and Niagara use the actor's real timestamp bracket, never individual particle age.
- Separate actors can seek to the same UTC time using SetMacroTimeUnixSeconds. A level-wide coordinator is outside this repair.

Vertical interpretation
- All 12 layers are labelled indices 0..11. NO has only index 0.
- LayerDisplaySpacingKm is a visual layout distance only, not measured altitude or layer thickness.
- Legacy property/function names containing Meters remain for Blueprint serialization compatibility;
  their macro slice values are now dimensionless layer indices.
- W is preserved in the loaded field but is not used for vertical advection: no physical height-to-layer conversion exists.
- U/V geographic versus model-grid rotation cannot be inferred from the supplied metadata; the existing east/north convention remains.

Materials
- M_MacroNcVolume stores (value, validity) in RG32F textures. It is separate from existing M_WindVolume.
- Run Content/Python/create_macro_nc_material.py inside UE only if the generated asset is missing.
- DX12/SM6 is required by the existing double-precision geospatial shaders.

Verification
- JxField compiled and linked in UE 5.5.4 Development.
- Tests/MacroNcReaderTests.cpp uses the same reader as UE; covers warped-grid interpolation,
  outside support, aliases, packed values, missing values, valid zero, irregular CF time and layer order.
- All variables from both supplied macro files were checked at first/last frames.
- The isolated UE test loaded all 10 PM25/wind frames, bound NS_WindField, and checked a mid-hour and final UTC timestamp.
- DX12/SM6 editor validation ended with 0 errors; no new material compile failure.
- Original experiment maps were not edited; in-scene visual acceptance and performance measurement are still separate work.
- Logs/reports/backups: Saved/MacroNcFix under the project root.
- On this machine UE/MSVC cannot compile through the Chinese project path. Use an ASCII alias for building;
  the runtime data reader itself supports the original Chinese path. The temporary R: alias used for verification is removed afterwards.
