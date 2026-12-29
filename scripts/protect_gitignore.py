from pathlib import Path

# PlatformIO `project init --ide vscode` always rewrites .gitignore from its
# vscode template. Keep the template identical to ours so that overwrite is a no-op.
CONTENT = """\
.vscode/
.pio/
.platformio/
builds
.DS_Store
.pio-core
.tools/
__pycache__/
*.py[cod]
"""


def _project_dir():
    try:
        Import("env")  # noqa: F821 — SCons extra_script
        return Path(env.subst("$PROJECT_DIR"))  # noqa: F821
    except NameError:
        return Path(__file__).resolve().parents[1]


def _vscode_tpl_dirs():
    dirs = []
    try:
        from platformio.project.integration.generator import ProjectGenerator

        dirs.append(Path(ProjectGenerator.get_ide_tpls_dir()) / "vscode")
    except Exception:
        pass
    home = Path.home() / ".platformio" / "penv" / "lib"
    dirs.extend(home.glob("python*/site-packages/platformio/project/integration/tpls/vscode"))
    seen = set()
    out = []
    for path in dirs:
        resolved = path.resolve() if path.is_dir() else path
        if resolved in seen or not path.is_dir():
            continue
        seen.add(resolved)
        out.append(path)
    return out


def restore_gitignore(root):
    path = root / ".gitignore"
    current = path.read_text(encoding="utf-8") if path.is_file() else ""
    if current != CONTENT:
        path.write_text(CONTENT, encoding="utf-8")
        print("Restored .gitignore")


def pin_pio_templates():
    for tpl_dir in _vscode_tpl_dirs():
        for name in (".gitignore.tpl", ".gitignore.optional.tpl"):
            path = tpl_dir / name
            if not path.is_file():
                continue
            current = path.read_text(encoding="utf-8")
            if current == CONTENT:
                continue
            path.write_text(CONTENT, encoding="utf-8")
            print(f"Pinned PlatformIO gitignore template: {path}")


restore_gitignore(_project_dir())
pin_pio_templates()
