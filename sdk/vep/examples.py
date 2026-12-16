"""Run with python -m vep.examples. All examples use the public asynchronous API."""
import argparse
import asyncio
import os

from . import Client


async def line(client, part, peer_part):
    session = await client.call("start", step_s=1e-6, delay_ticks=10, peer_part=peer_part,
                                bindings=[dict(part=part, mode="line", resistance_ohm=50)])
    epoch = session["epoch"]
    try:
        for tick in range(0, 30, 10):
            reply = await client.call("step", epoch=epoch, tick=tick, rows=[[]] * 10)
            for sample in reply["frames"]:
                print(sample["time_s"], sample["samples"][0], sample["peer_samples"][0])
    finally:
        await client.call("stop", epoch=epoch)


async def signal(client, part, mode):
    if mode == "source":
        binding = dict(part=part, mode=mode, resistance_ohm=50)
        rows = [[dict(part=part, e_V=v)] for v in (0, 5, 0, -5)]
    elif mode == "twoport":
        binding = dict(part=part, mode=mode)
        rows = [[dict(part=part, y_S=[g, -g, -g, g])] for g in (.02, .01)]
    else:
        binding = dict(part=part, mode="observe")
        rows = [[]] * 4
    session = await client.call("start", step_s=1e-6, bindings=[binding])
    try:
        result = await client.call("step", epoch=session["epoch"], tick=0, rows=rows)
        for sample in result["frames"]:
            print(sample["time_s"], sample["samples"])
    finally:
        await client.call("stop", epoch=session["epoch"])


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address")
    parser.add_argument("mode", choices=["list", "watch", "line", "source", "twoport", "observe", "replay"])
    parser.add_argument("--part", type=int)
    parser.add_argument("--peer-part", type=int)
    parser.add_argument("--record")
    parser.add_argument("--cafile")
    args = parser.parse_args()
    key = "VEP_READ_TOKEN" if args.mode == "watch" else "VEP_TOKEN"
    client = Client(args.address, os.environ[key], cafile=args.cafile)
    if args.mode == "list":
        print(await client.call("list"))
    elif args.mode == "watch":
        async for batch in client.samples():
            print(batch)
    elif args.mode == "replay":
        print("Verified ticks:", await client.replay(args.record))
    elif args.mode == "line":
        await line(client, args.part, args.peer_part)
    else:
        await signal(client, args.part, args.mode)


if __name__ == "__main__":
    asyncio.run(main())
