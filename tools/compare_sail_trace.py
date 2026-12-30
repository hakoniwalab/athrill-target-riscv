#!/usr/bin/env python3
"""Compare Athrill and Sail instruction by instruction through the tohost store."""
import argparse
import re
import struct
import subprocess
import sys
import tempfile
from collections import deque
from contextlib import contextmanager
from dataclasses import dataclass, field
from pathlib import Path


CSRS = {
    0x300: "mstatus", 0x305: "mtvec", 0x340: "mscratch", 0x341: "mepc",
    0x342: "mcause", 0x343: "mtval", 0x304: "mie",
}
PRIVILEGE = {"U": 0, "S": 1, "M": 3}
REGISTERS = {i: f"x{i}" for i in range(1, 32)}
ATH_INSN = re.compile(r"I hart=0 seq=\d+ clk=\d+ prv=(\d+) pc=([\da-fA-F]+) insn=([\da-fA-F]+)")
SAIL_INSN = re.compile(r"\[\d+\] \[([USM])\]: 0x([\da-fA-F]+) \(0x([\da-fA-F]+)\)")
SAIL_REG = re.compile(r"x(\d+) <- 0x([\da-fA-F]+)")
SAIL_CSR = re.compile(r"CSR .+? \(0x([\da-fA-F]+)\) <- 0x([\da-fA-F]+)")
SAIL_STORE = re.compile(r"mem\[W,0x([\da-fA-F]+)\] <- 0x([\da-fA-F]+)")
SAIL_MODE = re.compile(r"(trapping|ret-ing) from [USM] to ([USM])")
TRAP_CSRS = (0x342, 0x341, 0x343)


def sections(elf, wide):
    header = struct.Struct("<HHIQQQIHHHHHH" if wide else "<HHIIIIIHHHHHH")
    section = struct.Struct("<IIQQQQIIQQ" if wide else "<IIIIIIIIII")
    fields = header.unpack(elf.read(header.size))
    offset, stride, count = fields[5], fields[10], fields[11]
    if stride < section.size:
        raise ValueError("invalid ELF section header size")
    entries = []
    for index in range(count):
        elf.seek(offset + index * stride)
        entries.append(section.unpack(elf.read(section.size)))
    return entries


def tohost_address(path):
    """Read the static symbol table of a little-endian ELF32 or ELF64 file."""
    with open(path, "rb") as elf:
        ident = elf.read(16)
        if ident[:4] != b"\x7fELF" or ident[4:6] not in (b"\x01\x01", b"\x02\x01"):
            raise ValueError("expected little-endian ELF32 or ELF64")
        wide = ident[4] == 2
        entries = sections(elf, wide)
        symbol = struct.Struct("<IBBHQQ" if wide else "<IIIBBH")
        for entry in entries:
            if entry[1] != 2:  # SHT_SYMTAB
                continue
            start, size, link, stride = entry[4], entry[5], entry[6], entry[9]
            if link >= len(entries) or stride < symbol.size or size % stride:
                raise ValueError("invalid ELF symbol table")
            strings = entries[link]
            for pos in range(start, start + size, stride):
                elf.seek(pos)
                sym = symbol.unpack(elf.read(symbol.size))
                value, section_index = (sym[4], sym[3]) if wide else (sym[1], sym[5])
                name = sym[0]
                if section_index and name + 7 <= strings[5]:
                    elf.seek(strings[4] + name)
                    if elf.read(7) == b"tohost\0":
                        return value
    raise ValueError("missing tohost symbol")


@dataclass
class Step:
    pc: int
    insn: int | None
    privilege: int
    registers: dict = field(default_factory=dict)
    csrs: dict = field(default_factory=dict)
    stores: list = field(default_factory=list)
    trap: tuple | None = None

    def describe(self):
        bits = "fetch fault" if self.insn is None else f"{self.insn:#x}"
        return f"pc={self.pc:#x} insn={bits}"


def athrill_change(step, line):
    fields = dict(part.split("=") for part in line.split()[2:])
    if line.startswith("X"):
        step.registers[int(fields["reg"])] = int(fields["value"], 16)
    elif line.startswith("C"):
        number = int(fields["csr"], 16)
        if number in CSRS:
            step.csrs[number] = int(fields["value"], 16)
    elif line.startswith("W"):
        step.stores.append((int(fields["addr"], 16), int(fields["size"]), int(fields["value"], 16)))
    else:
        step.trap = tuple(int(fields[key], 16) for key in ("cause", "epc", "tval"))
        if step.insn == 0 and step.trap[0] in (0, 1, 12):
            step.insn = None


def athrill_steps(lines):
    step = None
    for line in lines:
        match = ATH_INSN.match(line)
        if match:
            if step is not None:
                yield step
            mode, pc, bits = match.groups()
            step = Step(int(pc, 16), int(bits, 16), int(mode))
        elif step is not None and line.startswith(("X hart=0 ", "C hart=0 ", "W hart=0 ", "T hart=0 ")):
            athrill_change(step, line)
    if step is not None:
        yield step


def finish_sail_step(step, trapping):
    if trapping:
        step.trap = tuple(step.csrs.get(n) for n in TRAP_CSRS)
        if None in step.trap:
            raise ValueError("incomplete Sail trap, expected mcause, mepc and mtval")
        if step.insn is None:
            step.pc = step.csrs[0x341]
    return step


def sail_steps(lines):
    step = None
    trapping = False
    for line in lines:
        line = line.strip()
        insn = SAIL_INSN.match(line)
        mode = SAIL_MODE.match(line)
        # --trace-step separates fetch faults even when there is no instruction.
        fetch_fault = mode and "fetch-" in line
        if step is not None and (not line or insn or fetch_fault or (mode and trapping)):
            yield finish_sail_step(step, trapping)
            step = None
            trapping = False
        if insn:
            privilege, pc, bits = insn.groups()
            step = Step(int(pc, 16), int(bits, 16), PRIVILEGE[privilege])
        elif mode:
            trapping = mode[1] == "trapping"
            if step is None:
                step = Step(0, None, 0)
            # Sail prints the incoming mode, Athrill the mode after execution.
            step.privilege = PRIVILEGE[mode[2]]
        elif step is not None:
            if match := SAIL_REG.match(line):
                reg = int(match[1])
                if 1 <= reg <= 31:
                    step.registers[reg] = int(match[2], 16)
            elif match := SAIL_CSR.match(line):
                number = int(match[1], 16)
                if number in CSRS:
                    step.csrs[number] = int(match[2], 16)
            elif match := SAIL_STORE.match(line):
                # Sail prints two hex digits per byte, including leading zeros.
                step.stores.append((int(match[1], 16), len(match[2]) // 2, int(match[2], 16)))
    if step is not None:
        yield finish_sail_step(step, trapping)


@dataclass
class State:
    registers: dict = field(default_factory=dict)
    csrs: dict = field(default_factory=dict)

    def update(self, step):
        self.registers.update(step.registers)
        self.csrs.update(step.csrs)

    def athrill_trap(self, step):
        # Athrill emits T only when mcause changes. A second trap can
        # update mepc and mtval while leaving the cause unchanged.
        if step.trap is not None:
            return step.trap
        writes_mepc = (step.insn is not None and step.insn & 0x7f == 0x73
                       and step.insn >> 20 == 0x341)
        if step.csrs.get(0x341) == step.pc and not writes_mepc:
            return tuple(self.csrs.get(n) for n in TRAP_CSRS)
        return None


def same_instruction(ath, sail):
    if ath == sail:
        return True
    # A cached compressed instruction is printed expanded by Athrill.
    # Even an expansion can fit in 16 bits (c.nop becomes 0x13).
    return (ath is not None and sail is not None and sail <= 0xffff and sail & 3 != 3
            and (ath > 0xffff or ath & 3 == 3))


def compare_state(left, right, names):
    for key, name in names.items():
        if key in left and key in right and left[key] != right[key]:
            return name, left[key], right[key]
    return None


def difference(ath, sail, left, right, ignore_csr):
    if ath.pc != sail.pc:
        return "PC", ath.pc, sail.pc
    if not same_instruction(ath.insn, sail.insn):
        return "instruction", ath.insn, sail.insn
    if ath.stores != sail.stores:
        return "stores", ath.stores, sail.stores
    trap = left.athrill_trap(ath)
    if trap != sail.trap:
        return "trap (mcause, mepc, mtval)", trap, sail.trap
    if ath.privilege != sail.privilege:
        return "privilege", ath.privilege, sail.privilege
    mismatch = compare_state(left.registers, right.registers, REGISTERS)
    if mismatch or ignore_csr:
        return mismatch
    return compare_state(left.csrs, right.csrs, CSRS)


def display(value):
    if isinstance(value, int):
        return f"{value:#x}"
    if isinstance(value, tuple):
        return "(" + ", ".join(display(item) for item in value) + ")"
    if isinstance(value, list):
        return "[" + ", ".join(display(item) for item in value) + "]"
    return str(value)


def report(name, number, step, mismatch, history):
    item, left, right = mismatch
    pc = f"{step.pc:#x}" if step else "end"
    print(f"{name}: step {number} PC {pc} {item}: Athrill={display(left)} Sail={display(right)}")
    print("  Previous instructions:")
    for index, previous in history:
        print(f"  {index}: {previous}")


def compare(name, athrill, sail, tohost, limit, ignore_csr=False):
    left, right = State(), State()
    history = deque(maxlen=5)
    for number in range(1, limit + 1):
        ath = next(athrill, None)
        ref = next(sail, None)
        if ath is None or ref is None:
            mismatch = ("end before tohost", ath.describe() if ath else "end",
                        ref.describe() if ref else "end")
            report(name, number, ath or ref, mismatch, history)
            return number - 1, False
        left.update(ath)
        right.update(ref)
        mismatch = difference(ath, ref, left, right, ignore_csr)
        if mismatch:
            report(name, number, ath, mismatch, history)
            return number, False
        if any(address == tohost for address, _, _ in ath.stores):
            return number, True
        history.append((number, ref.describe()))
    print(f"{name}: limit {limit} reached before tohost")
    return limit, False


def trace_lines(process, name):
    last = ""
    timed_out = False
    for line in process.stdout:
        if line.strip():
            last = line.strip()
        if line.startswith("EXIT for timeout("):
            timed_out = True
        yield line
    status = process.wait()
    if status and not timed_out:
        print(f"{name} exited with status {status}. {last}")


@contextmanager
def trace(command, name):
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, errors="replace")
    try:
        yield trace_lines(process, name)
    finally:
        if process.poll() is None:
            process.kill()
        process.stdout.close()
        process.wait()


def run(args, elf, memory, device):
    tohost = tohost_address(elf)
    athrill = [args.athrill, "-c1", "-m", memory, "-d", device, f"-t{args.limit}", elf]
    sail = [args.sail, "--config", args.sail_config]
    if args.sail_override:
        sail.extend(["--config-override", args.sail_override])
    sail.extend(["--trace-instr", "--trace-gpr", "--trace-csr", "--trace-mem",
                 "--trace-exception", "--trace-step", "--inst-limit", str(args.limit), elf])
    with trace(athrill, "Athrill") as ath_lines, trace(sail, "Sail") as sail_lines:
        return compare(elf, athrill_steps(ath_lines), sail_steps(sail_lines),
                       tohost, args.limit, args.ignore_csr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--athrill", required=True)
    parser.add_argument("--sail", required=True)
    parser.add_argument("--sail-config", required=True)
    parser.add_argument("--sail-override")
    parser.add_argument("--memory", type=Path)
    parser.add_argument("--limit", type=int, default=20000)
    parser.add_argument("--ignore-csr", action="store_true",
                        help="skip CSR state comparisons, still check traps and control flow")
    parser.add_argument("elf", nargs="+", type=Path)
    args = parser.parse_args()
    if args.limit < 1:
        parser.error("--limit must be positive")
    total = differences = 0
    with tempfile.TemporaryDirectory(dir=".") as directory:
        device = Path(directory, "device.txt")
        device.write_text("DEBUG_FUNC_ENABLE_SKIP_CLOCK TRUE\nDEBUG_FUNC_RISCV_TRACE 1\n")
        memory = args.memory
        if memory is None:
            memory = Path(directory, "memory.txt")
            memory.write_text("RAM, 0x80000000, 128\n")
        for elf in args.elf:
            try:
                count, matched = run(args, elf, memory, device)
            except (OSError, ValueError, struct.error, KeyError) as error:
                print(f"{elf}: {error}")
                count, matched = 0, False
            total += count
            differences += not matched
    print(f"programs={len(args.elf)} instructions compared={total} differences={differences}")
    return int(differences != 0)


if __name__ == "__main__":
    sys.exit(main())
