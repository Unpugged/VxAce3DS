#pragma once
#ifdef HAVE_MRUBY
/* Stops every sound, the streaming thread and the DSP. Safe if audio never started. */
void audio_shutdown(void);
#endif
