# store/

App and engine sources:

- `fdroid/` — reader for F-Droid's signed `index-v2` (stage A1): signature check, bounded JSON parsing, the lines the
  LordOS Store shows. Built to run as a sandboxed helper that receives the index as an fd.
- Engine catalogs (Wine builds, GE-Proton, Android images): signed JSON, one SHA-256 per file (stages A1 and W2).
