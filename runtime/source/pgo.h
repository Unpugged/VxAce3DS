#pragma once
/* Recording for profile-guided builds (tools/pgo.md). Does nothing in a normal build. */
#ifdef VX_PGO_GEN
void pgo_update(void);
#else
static inline void pgo_update(void) {}
#endif
