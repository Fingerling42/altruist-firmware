from pathlib import Path

Import("env")

# shortcut: this fixes the pinned Arduino core until the upstream driver reports partial writes.
WRITE_TAIL = """    if (to_send && !usb_serial_jtag_ll_txfifo_writable()) {
      connected = false;
      flushTXBuffer(buffer + so_far, to_send);
    }
  }
  xSemaphoreGive(tx_lock);
  return size;"""
FIXED_WRITE_TAIL = WRITE_TAIL.replace(
    "    }\n  }\n",
    """    } else if (to_send) {
      // The connection changed mid-write and the pending suffix was not queued.
      size = so_far;
    }
  }
""",
)


def patch_hwcdc(build_env, node):
    source = Path(node.srcnode().get_abspath())
    framework = Path(build_env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    if source.resolve() != (framework / "cores" / "esp32" / "HWCDC.cpp").resolve():
        return node
    original = source.read_text(encoding="utf-8")
    if original.count(WRITE_TAIL) != 1:
        raise RuntimeError(f"Expected HWCDC::write tail not found in {source}; review the USB CDC fix")
    patched = original.replace(WRITE_TAIL, FIXED_WRITE_TAIL)
    directory = Path(build_env.subst("$PROJECT_DIR")) / ".pio" / "hwcdc" / build_env.subst("$PIOENV")
    directory.mkdir(parents=True, exist_ok=True)
    output = directory / source.name
    if not output.exists() or output.read_text(encoding="utf-8") != patched:
        output.write_text(patched, encoding="utf-8")
    return build_env.StaticObject(node.get_abspath() + ".o", str(output))[0]


env.AddBuildMiddleware(patch_hwcdc, "*HWCDC.cpp")
