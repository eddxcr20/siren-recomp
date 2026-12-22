import re

DROPPED = {"Achievements", "GameList"}
RENDERERS = {"null": "11", "sw": "13", "user": None}


def parse_ini(text: str) -> dict[str, list[tuple[str, str]]]:
    sections: dict[str, list[tuple[str, str]]] = {}
    current = None
    for line in text.splitlines():
        m = re.match(r"^\[(.+)\]\s*$", line)
        if m:
            current = m.group(1)
            sections.setdefault(current, [])
            continue
        if current is not None and "=" in line:
            key, value = line.split("=", 1)
            sections[current].append((key.strip(), value.strip()))
    return sections


def render_ini(sections: dict[str, list[tuple[str, str]]]) -> str:
    blocks = []
    for name, pairs in sections.items():
        body = "".join(f"{k} = {v}\n" for k, v in pairs)
        blocks.append(f"[{name}]\n{body}")
    return "\n".join(blocks)


def put(sections: dict[str, list[tuple[str, str]]], section: str,
        key: str, value: str):
    pairs = [(k, v) for k, v in sections.get(section, []) if k != key]
    sections[section] = pairs + [(key, value)]


def isolated_ini(user_ini: str, bios_dir: str, slot: int = 28011,
                 renderer: str = "null", audio: bool = False) -> str:
    sections = {name: pairs for name, pairs in parse_ini(user_ini).items()
                if name not in DROPPED}
    put(sections, "Achievements", "Enabled", "false")
    put(sections, "Folders", "Bios", bios_dir)
    put(sections, "EmuCore", "EnablePINE", "true")
    put(sections, "EmuCore", "PINESlot", str(slot))
    put(sections, "EmuCore", "CdvdVerboseReads", "true")
    put(sections, "EmuCore", "EnableDiscordPresence", "false")
    put(sections, "EmuCore", "SavestateCompressionType", "0")
    put(sections, "EmuCore", "BackupSavestate", "false")
    put(sections, "EmuCore/Speedhacks", "vuThread", "false")
    if RENDERERS[renderer]:
        put(sections, "EmuCore/GS", "Renderer", RENDERERS[renderer])
    put(sections, "SPU2/Output", "Backend", "SDL" if audio else "Null")
    put(sections, "UI", "ConfirmShutdown", "false")
    put(sections, "UI", "StartFullscreen", "false")
    put(sections, "Logging", "EnableFileLogging", "true")
    put(sections, "Logging", "EnableTimestamps", "true")
    put(sections, "Logging", "EnableEEConsole", "true")
    put(sections, "Logging", "EnableIOPConsole", "true")
    return render_ini(sections)
