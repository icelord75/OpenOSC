from pathlib import Path
import os
import re
import sys

Import("env")

root = Path(env.subst("$PROJECT_DIR"))
sys.path.insert(0, str(root / "scripts"))
import board_config  # noqa: E402
import boot_splash  # noqa: E402
import generate_board_config  # noqa: E402
import i18n  # noqa: E402
import vector_table  # noqa: E402

stale = generate_board_config.stale()
if stale:
    sys.exit("Generated board files are out of date; run scripts/generate_board_config.py: "
             + ", ".join(path.name for path in stale))
try:
    stale = i18n.stale()
except i18n.LocaleError as error:
    sys.exit(f"Translations: {error}")
if stale:
    sys.exit("Generated translation tables are out of date; run scripts/i18n.py generate: "
             + ", ".join(path.name for path in stale))
board = board_config.load(env.subst("$BOARD"))
gd32 = env.GetProjectOption("custom_openosc_mcu", "") == "gd32h737"
if gd32:
    board = board_config.gd32h737(board)
    env.Replace(BOARD_F_CPU="400000000L")  # Recovery and application startup before restoring settings.
    env.Append(CPPDEFINES=["OPENOSC_GD32H737"], LINKFLAGS=["-Wl,--defsym=__openosc_gd32h737=1"])
image_kind = env.GetProjectOption("custom_openosc_image")
if gd32 and image_kind == "application":
    # Materialize constants in instructions instead of loading literal pools
    # via the data cache during flash instruction fetches. Apply at LTO too.
    env.Append(CCFLAGS=["-mslow-flash-data"], LINKFLAGS=["-mslow-flash-data"])
if image_kind == "application":
    # The nano library copies and clears memory byte by byte. Resolve these routines before the
    # application objects introduce other references. Keep nano.specs for printf and the rest.
    env.Append(LINKFLAGS=["-Wl,-u,memcpy,-u,memset,-l:libc.a"])

    def check_libc(source, target, env):
        # A link order change could silently mix incompatible newlib and
        # nano stdio state. Only pull in the standalone memory routines.
        try:
            link_map = Path(env.subst("$BUILD_DIR/firmware.map")).read_text(errors="replace")
            members = set(re.findall(r"\blibc\.a\(([^)]+)\)", link_map))
            if members != {"libc_a-memcpy.o", "libc_a-memset.o"}:
                raise RuntimeError(f"Expected only memcpy and memset from libc.a, found {sorted(members)}")
        except (OSError, RuntimeError):
            # Do not let an incremental build package an unchecked ELF.
            Path(str(target[0])).unlink(missing_ok=True)
            raise

    env.AddPostAction("$BUILD_DIR/${PROGNAME}.elf", check_libc)

generated = Path(env.subst("$BUILD_DIR")) / "generated"
try:
    boot_splash.generate(root, generated / "boot_splash_images.hpp", image_kind == "application")
except (OSError, ValueError) as error:
    sys.exit(f"Boot splash: {error}")
env.Append(CPPPATH=[str(generated)])
env.Append(CPPDEFINES=[("OPENOSC_BOARD", board.model)])
include_dirs = [
    "include", "vendor/cmsis", "vendor/hal/Inc", "vendor/fatfs",
]
if not gd32:
    include_dirs.extend(["vendor/usb/Core/Inc", "vendor/usb/Class/MSC/Inc"])
env.Append(CPPPATH=[str(root / path) for path in include_dirs])
env.Append(ASFLAGS=["-mfloat-abi=hard", "-mfpu=fpv5-d16"])
env.Append(CXXFLAGS=["-std=gnu++17", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics"])
env.Append(LINKFLAGS=["-flto", "-nostartfiles", "-mfloat-abi=hard", "-mfpu=fpv5-d16",
                      "--specs=nano.specs", "--specs=nosys.specs",
                      "-Wl,-Map," + env.subst("$BUILD_DIR/firmware.map")])
env.Append(LIBPATH=[str(root / "ld")], LIBS=["c", "gcc", "nosys"])
if gd32:
    # Use only the matching peripheral drivers. RCU, FMC and the USB stack are target-specific.
    env.BuildSources(env.subst("$BUILD_DIR/vendor/hal/Src"), str(root / "vendor/hal/Src"),
                     src_filter=["-<*>", "+<stm32h7xx_hal_gpio.c>", "+<stm32h7xx_hal_ltdc.c>",
                                 "+<stm32h7xx_hal_spi.c>", "+<stm32h7xx_hal_cortex.c>"])
else:
    for folder in ("vendor/hal/Src", "vendor/usb/Core/Src", "vendor/usb/Class/MSC/Src"):
        env.BuildSources(env.subst("$BUILD_DIR/") + folder, str(root / folder))
env.BuildSources(env.subst("$BUILD_DIR/vendor/fatfs"), str(root / "vendor/fatfs"),
                 src_filter=["+<ff.c>", "+<ffunicode.c>"])

if image_kind == "application":
    import cmsis_dsp  # noqa: E402
    import arabic_script  # noqa: E402
    import font_pack  # noqa: E402
    # The localized faces: their metrics and English's bitmaps into this build, the others into the
    # package's font pack.
    fonts = generated / "fonts"
    catalog = generated / "i18n"
    try:
        locales = i18n.build_locales(os.environ)
        if gd32:
            # The replacement MCU uses 400 MHz for USB/fallback and 600 MHz for the guarded profile.
            for locale in locales:
                for key in ("header_performance", "msg_clock_did_not_lock_200_mhz_fallback",
                            "msg_360_mhz_not_started_boot_guard_unavailable",
                            "msg_restart_refused_360_mhz_guard_unavailable_200", "boot_guard_unavailable",
                            "boot_guard_not_confirmed", "boot_guard_not_confirmed_saved"):
                    entry = locale.entries.get(key)
                    if entry:
                        entry.variants = {name: text.replace("200", "400").replace("360", "600")
                                          for name, text in entry.variants.items()}
        header, source, _ = i18n.render(locales)
        header_path = catalog / "openosc/i18n/text_id.hpp"
        header_path.parent.mkdir(parents=True, exist_ok=True)
        for path, content in ((header_path, header), (catalog / "catalog.cpp", source)):
            if not path.exists() or path.read_text(encoding="utf-8") != content:
                path.write_text(content, encoding="utf-8")
        env.Prepend(CPPPATH=[str(catalog)])
        font_pack.generate(fonts, locales=locales)
        # LVGL's bidi pass buffers every drawn line, LTR ones too: only a catalog with an Arabic-script
        # language (its own name in that script) builds it in.
        if any(arabic_script.uses_script(locale.name) for locale in locales):
            env.Append(CPPDEFINES=[("LV_USE_BIDI", 1)])
    except (OSError, i18n.LocaleError, font_pack.PackError) as error:
        sys.exit(f"Localized firmware: {error}")
    env.BuildSources(env.subst("$BUILD_DIR/i18n"), str(catalog), src_filter=["-<*>", "+<catalog.cpp>"])
    env.Append(CPPPATH=[str(fonts), str(root / "vendor/lvgl")]) # lvgl.h for these files as for the project's.
    env.BuildSources(env.subst("$BUILD_DIR/generated_fonts"), str(fonts), src_filter=["+<*.c>"])
    env.Append(CPPPATH=[str(cmsis_dsp.INCLUDE)], CPPDEFINES=cmsis_dsp.DEFINES)
    dsp_root = root / "vendor/cmsis_dsp/Source"
    env.BuildSources(env.subst("$BUILD_DIR/vendor/cmsis_dsp"), str(dsp_root),
                     src_filter=["-<*>"] + [f"+<{p.relative_to(dsp_root).as_posix()}>" for p in cmsis_dsp.SOURCES])
    zlib_root = root / "vendor/zlib/src"
    env.Append(CPPPATH=[str(zlib_root)], CPPDEFINES=["Z_SOLO", "NO_GZIP"])
    env.BuildSources(env.subst("$BUILD_DIR/vendor/zlib"), str(zlib_root))
    env.BoardConfig().update("upload.maximum_size", board.max_payload)
    env.Append(LINKFLAGS=[f"-Wl,--defsym=__openosc_flash_end=0x{board.flash_end:08X}"])
    env.Append(LIBS=["m"])
    version = (root / "VERSION").read_text().strip()
    if board.model == 703 and not gd32:
        env.Append(CPPDEFINES=["OPENOSC_BRIDGE_CHAIN"])
    if board.model == 703 and not gd32 and "OPENOSC_BRIDGE_TMC" in os.environ.get("PLATFORMIO_BUILD_FLAGS", ""):
        version += "-dbg"
    env.Append(CPPDEFINES=[("OPENOSC_VERSION", '\\"' + version + '\\"')])

    def package_application(source, target, env):
        import importlib.util
        spec = importlib.util.spec_from_file_location("openosc_package", root / "scripts/package_image.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        image = Path(str(target[0]))
        vector_table.check(image.with_suffix(".elf"), image)
        output = image.with_name(module.image_name(board))
        marked = module.add_trailer(image.read_bytes(), board)
        image.write_bytes(marked)
        pack = (fonts / "font_pack.bin").read_bytes() # The pack this image was compiled against.
        resources = [(module.RESOURCE_FONTS, pack)] if pack else []
        output.write_bytes(module.bundle(module.package(marked, version, board), resources, board))
        resource = f"font pack {font_pack.file_name(pack)}" if pack else "no font pack required"
        print(f"Packaged {output.name}: {output.stat().st_size} bytes, version {version}, "
              f"{resource}")

    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", package_application)
elif image_kind == "recovery":
    import bin_to_ztk  # noqa: E402
    if gd32:
        import gd32_install

    def package_recovery(source, target, env):
        image = Path(str(target[0]))
        vector_table.check(image.with_suffix(".elf"), image)
        if gd32:
            output = image.with_name(f"OpenOSC-Recovery-{board.name}.bin")
            output.write_bytes(gd32_install.recovery_image(image.read_bytes(), board))
            print(f"Boot directly from {output.name} at 0x08000000")
            return
        model = bin_to_ztk.MODELS[str(board.model)]
        output = image.with_name(model.filename)
        container = bin_to_ztk.ZtkContainer.pack(image.read_bytes(), model)
        bin_to_ztk.ZtkContainer.unpack(container, model)
        output.write_bytes(container)
        print(f"Packaged {output.name}: {output.stat().st_size} bytes")

    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", package_recovery)

