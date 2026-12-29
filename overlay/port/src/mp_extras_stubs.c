/* MidasPinedra: stand-ins for the optional local test extras (local/extras, outside the
 * repository): the 4-player bot harness (GE_MPBOTS) and the per-tick state hash
 * (GE_STATEHASH). The build's hooks call these; without the extras they do nothing, and the
 * extras' own definitions replace them when present. */
__attribute__((weak)) void mpBotPad(int idx, void *pad)
{
    (void) idx;
    (void) pad;
}

__attribute__((weak)) void mpStateHashTick(void)
{
}
