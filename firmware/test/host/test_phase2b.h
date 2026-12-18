// Phase 2b host tests and the import tool's helper modes (test_phase2b.c).
#pragma once

void test_phase2b_all(void);
int phase2b_import_stock(const char *gs_path, const char *outdir);
int phase2b_blob_decode(const char *kind, const char *path);
int phase2b_brightness_table(void);
