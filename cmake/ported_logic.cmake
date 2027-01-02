# Ported game logic rounds after every operation, as the original does: no fused multiply-add. Our default CPU flags fuse a*b-c, which changed results of the ported
# walk on one tick in five. The headers of ported logic (game/src/ai/) refuse to compile without MD_PORTED_LOGIC, so every file that includes one is listed in a call of this.
function(md_ported_logic)
    set_source_files_properties(${ARGN} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off" COMPILE_DEFINITIONS MD_PORTED_LOGIC SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
endfunction()
