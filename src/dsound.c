/* DirectSound shim.
 *
 * Razor imports DSOUND.dll!#2, which is DirectSoundEnumerateA (two stdcall
 * arguments).  Its enumeration callback calls CoCreateInstance on
