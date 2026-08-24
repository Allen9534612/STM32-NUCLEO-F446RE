Import("env")

# SCons' generic link command only pulls in $LINKFLAGS, not $CCFLAGS, so the
# -mfpu/-mfloat-abi flags from platformio.ini (needed to match the FreeRTOS
# ARM_CM4F hard-float port) must be added to LINKFLAGS explicitly as well,
# otherwise the final link fails with "uses VFP register arguments" errors.
env.Append(
    LINKFLAGS=["-mfpu=fpv4-sp-d16", "-mfloat-abi=hard"]
)
