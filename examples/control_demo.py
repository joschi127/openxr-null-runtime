#!/usr/bin/env python3
"""Example client for controlling openxr-null-runtime at runtime.

Works with either the Windows named pipe (OXR_NULL_PIPE) or the polled control
file (OXR_NULL_CONTROL) using only the Python standard library.

Examples:
    # Run a short pose/action/capture demo over a named pipe:
    python examples/control_demo.py --pipe \\\\.\\pipe\\openxr_null

    # Run a smooth yaw sweep and capture frames along the way:
    python examples/control_demo.py --pipe \\\\.\\pipe\\openxr_null --sweep --steps 8 --capture

    # Walk forward with a vector2 action for 2 seconds:
    python examples/control_demo.py --pipe \\\\.\\pipe\\openxr_null --walk --action thumbstick --duration 2.0

    # Press a boolean button/trigger action (e.g. trigger or button_a) once:
    python examples/control_demo.py --pipe \\\\.\\pipe\\openxr_null --press trigger

    # Send a single command via a control file:
    python examples/control_demo.py --file C:\\temp\\oxr_ctrl.txt --send "capture shot1"
"""

import argparse
import os
import sys
import time
from typing import Iterable


def send_commands(lines: Iterable[str], pipe_name: str = "", file_path: str = "") -> None:
    payload = ("\n".join(lines) + "\n").encode("utf-8")
    if pipe_name:
        with open(pipe_name, "wb", buffering=0) as pipe:
            pipe.write(payload)
            pipe.flush()
    elif file_path:
        tmp_path = file_path + ".tmp"
        with open(tmp_path, "wb") as fh:
            fh.write(payload)
        os.replace(tmp_path, file_path)
    else:
        raise ValueError("Specify either --pipe or --file.")


def run_demo(pipe_name: str, file_path: str, capture: bool) -> None:
    print("1) Resetting poses and actions...")
    send_commands(["reset"], pipe_name, file_path)
    time.sleep(0.2)

    print("2) Moving head and raising right hand...")
    cmds = [
        "head pos 0.0 1.70 0.0",
        "head rot 15.0 -5.0 0.0",
        "hand right pos 0.25 1.35 -0.40",
        "hand right rot 0.0 20.0 0.0",
    ]
    if capture:
        cmds.append("capture demo_pose")
    send_commands(cmds, pipe_name, file_path)
    time.sleep(0.5)

    print("3) Triggering sample actions (trigger bool, grip float, thumbstick vec2)...")
    send_commands(
        [
            "action bool trigger 1",
            "action float grip 0.85",
            "action vec2 thumbstick 0.0 1.0",
        ],
        pipe_name,
        file_path,
    )
    time.sleep(0.3)

    print("4) Releasing actions and resetting head...")
    send_commands(
        [
            "action bool trigger 0",
            "action float grip 0.0",
            "action vec2 thumbstick 0.0 0.0",
            "head reset",
        ],
        pipe_name,
        file_path,
    )
    print("Demo complete.")


def run_sweep(
    pipe_name: str,
    file_path: str,
    start_yaw: float,
    end_yaw: float,
    steps: int,
    interval: float,
    capture: bool,
) -> None:
    steps = max(2, steps)
    for i in range(steps):
        t = i / (steps - 1)
        yaw = start_yaw + (end_yaw - start_yaw) * t
        cmds = [f"head rot {yaw:.2f} 0.0 0.0"]
        if capture:
            cmds.append(f"capture sweep_{i:02d}")
        send_commands(cmds, pipe_name, file_path)
        print(f"step {i + 1}/{steps}: yaw={yaw:.2f} deg")
        time.sleep(interval)
    send_commands(["head reset"], pipe_name, file_path)


def run_walk(
    pipe_name: str,
    file_path: str,
    action_name: str,
    x: float,
    y: float,
    duration: float,
    capture: bool,
) -> None:
    print(f"Walking via '{action_name}' ({x:.2f}, {y:.2f}) for {duration:.2f}s...")
    cmds = [f"action vec2 {action_name} {x:.3f} {y:.3f}"]
    if capture:
        cmds.append("capture walk_start")
    send_commands(cmds, pipe_name, file_path)
    time.sleep(max(0.05, duration))
    stop_cmds = [f"action vec2 {action_name} 0.0 0.0"]
    if capture:
        stop_cmds.append("capture walk_end")
    send_commands(stop_cmds, pipe_name, file_path)
    print("Walk complete.")


def run_press(
    pipe_name: str,
    file_path: str,
    action_name: str,
    hold: float,
    capture: bool,
) -> None:
    print(f"Pressing '{action_name}' for {hold:.2f}s...")
    cmds = [f"action bool {action_name} 1"]
    if capture:
        cmds.append(f"capture press_{action_name}")
    send_commands(cmds, pipe_name, file_path)
    time.sleep(max(0.05, hold))
    send_commands([f"action bool {action_name} 0"], pipe_name, file_path)
    print("Released.")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Send pose, action, and capture commands to openxr-null-runtime."
    )
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--pipe", help=r"Named pipe path, e.g. \\.\pipe\openxr_null")
    target.add_argument("--file", help="Control file path (OXR_NULL_CONTROL)")
    parser.add_argument("--send", action="append", help="Raw command line to send (repeatable)")
    parser.add_argument("--sweep", action="store_true", help="Run a yaw sweep instead of the basic demo")
    parser.add_argument("--walk", action="store_true", help="Hold a vec2 stick action to walk, then release")
    parser.add_argument("--press", metavar="ACTION", help="Press and release a boolean action once (e.g. trigger, a_button)")
    parser.add_argument("--action", default="thumbstick", help="Action name for --walk (default: thumbstick)")
    parser.add_argument("--dir", nargs=2, type=float, metavar=("X", "Y"), default=[0.0, 1.0], help="Stick X Y for --walk (default: 0 1)")
    parser.add_argument("--duration", type=float, default=1.5, help="Hold duration in seconds for --walk (default: 1.5)")
    parser.add_argument("--hold", type=float, default=0.15, help="Hold duration in seconds for --press (default: 0.15)")
    parser.add_argument("--start-yaw", type=float, default=-30.0, help="Sweep start yaw in degrees")
    parser.add_argument("--end-yaw", type=float, default=30.0, help="Sweep end yaw in degrees")
    parser.add_argument("--steps", type=int, default=7, help="Number of sweep steps")
    parser.add_argument("--interval", type=float, default=0.25, help="Seconds between sweep steps")
    parser.add_argument("--capture", action="store_true", help="Request PNG captures during demo/sweep")

    args = parser.parse_args()

    try:
        if args.send:
            send_commands(args.send, args.pipe or "", args.file or "")
        elif args.walk:
            run_walk(
                args.pipe or "",
                args.file or "",
                args.action,
                args.dir[0],
                args.dir[1],
                args.duration,
                args.capture,
            )
        elif args.press:
            run_press(
                args.pipe or "",
                args.file or "",
                args.press,
                args.hold,
                args.capture,
            )
        elif args.sweep:
            run_sweep(
                args.pipe or "",
                args.file or "",
                args.start_yaw,
                args.end_yaw,
                args.steps,
                args.interval,
                args.capture,
            )
        else:
            run_demo(args.pipe or "", args.file or "", args.capture)
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
