/* Non-loadable slots for ChipIntelliVoice. Sort specializations so source
 * file order does not affect IDs. Match before .rodata and .sdata2. */
.ci_asr_slots 1 (INFO) : {
    KEEP(*(SORT_BY_NAME(.*CiVWakeSlotE)))
    KEEP(*(SORT_BY_NAME(.*CiVCmdSlotE)))
}
/* An explicit CWSL board setting also builds non-Voice sketches. Only
 * firmware with no linked Voice recognition slots can use legacy templates. */
__ci_allow_legacy_cwsl = (SIZEOF(.ci_asr_slots) == 0);
.ci_voice_slots 65537 (INFO) : {
    KEEP(*(SORT_BY_NAME(.*CiVTtsSlotE)))
    KEEP(*(SORT_BY_NAME(.*CiVMp3SlotE)))
}
.ci_voice 0 (INFO) : {
    KEEP(*(.*CiVoiceMetaE))
}
ASSERT(SIZEOF(.ci_asr_slots) <= 65524, "too many Voice recognition entries")
ASSERT(SIZEOF(.ci_voice_slots) <= 65334, "too many Voice audio entries")

/* Only learning builds supply the 2-byte count. Reserve one pair of
 * uint16_t (persistent command ID, template tag) per linked ASR slot.
 * citool-cli fills this table in the host image after the final link. */
.ci_voice_ids : ALIGN(2) {
    __ci_voice_bindings = .;
    KEEP(*(.ci_voice_anchor))
    . += (. != __ci_voice_bindings ? 4 * SIZEOF(.ci_asr_slots) : 0);
} >SRAM AT>SRAM
