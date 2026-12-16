"""Generate small VEP circuits through the same MCP tools used by clients."""
import argparse
import asyncio
from pathlib import Path

from .solver import Solver


async def make_project(exe, path, kind):
    """Battery has 1.5 Ω internal resistance. Use 48.5 Ω to make a 50 Ω source."""
    s = Solver(exe, "")

    async def add(name, x, **props):
        return (await s.tool("add_part", type=name, x=x, y=0, properties=props))["id"]

    async def connect(a, pin, b, terminal):
        await s.tool("connect", from_part=a, from_pin=pin, to_part=b, to_pin=terminal)

    try:
        await s.open()
        await s.tool("new_design")
        port = await add("vep_twoport" if kind == "twoport" else "vep_terminal", 0)
        if kind in ("source", "twoport"):
            bat = await add("battery", -3000, voltage="5V")
            series = await add("resistor", -1500, resistance="48.5Ω")
            await connect(bat, "plus", series, "pin0")
            await connect(series, "pin1", port, 1)
            await connect(bat, "minus", port, 3 if kind == "twoport" else 2)
        if kind in ("load", "twoport", "open"):
            load = await add("resistor", 1500, resistance="1GΩ" if kind == "open" else "50Ω")
            await connect(load, "pin0", port, 2 if kind == "twoport" else 1)
            await connect(load, "pin1", port, 3 if kind == "twoport" else 2)
        if kind == "short":
            await connect(port, 1, port, 2)
        await s.tool("save_design", path=str(path))
        return port
    finally:
        await s.close()


async def create(binary, directory):
    directory.mkdir(mode=0o700)
    for kind in ("source", "load", "twoport", "open", "short"):
        path = directory / (kind + ".pvt")
        part = await make_project(binary, path, kind)
        print(f"{path.name}  part={part}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("directory", type=Path, help="new output directory")
    args = parser.parse_args()
    asyncio.run(create(args.binary.resolve(strict=True), args.directory))
