#!/usr/bin/env python3
"""Generate a deterministic IMC test with forward-only control flow."""
import argparse
import random
from pathlib import Path


BRANCHES = ("beq", "bne", "blt", "bge", "bltu", "bgeu", "c.beqz", "c.bnez")
JUMPS = ("jal", "jalr", "c.j", "c.jr", "c.jalr")
MEMORY = ("lb", "lbu", "lh", "lhu", "lw", "sb", "sh", "sw", "c.lw", "c.sw", "c.lwsp", "c.swsp")
NONZERO_IMMEDIATES = list(range(-32, 0)) + list(range(1, 32))


def operands(rng, xlen):
    sign = 1 << (xlen - 1)
    edges = (0, 1, -1, -2, sign, sign - 1, 0x7fff, 0x8000, 0xffff,
             0x7fffffff, 0x80000000, 0xffffffff, 0x55555555, 0xaaaaaaaa)
    values = list(edges)
    values.extend(rng.choice(edges) for _ in range(128 - len(values)))
    values.extend(rng.getrandbits(xlen) for _ in range(128))
    rng.shuffle(values)
    return values


def operations(xlen):
    ops = """
        add sub sll slt sltu xor srl sra or and addi slti sltiu xori ori andi
        slli srli srai lui auipc fence fence.i
        mul mulh mulhsu mulhu div divu rem remu
        c.nop c.addi c.li c.lui c.addi4spn c.addi16sp c.slli c.srli c.srai
        c.andi c.mv c.add c.sub c.xor c.or c.and
    """.split()
    ops.extend(BRANCHES + JUMPS + MEMORY)
    if xlen == 32:
        ops.append("c.jal")
    else:
        ops.extend("""
            addw subw sllw srlw sraw addiw slliw srliw sraiw
            mulw divw divuw remw remuw lwu ld sd
            c.addiw c.addw c.subw c.ld c.sd c.ldsp c.sdsp
        """.split())
    return ops


class Program:
    def __init__(self, xlen, seed):
        self.xlen = xlen
        self.rng = random.Random(seed)
        self.values = operands(self.rng, xlen)
        self.reload_index = 0
        self.lines = []
        self.remaining = 0

    def reg(self, prime=False):
        # x2 is the stack base, x5/x6 are scratch, x7/x8 are data bases.
        return f"x{self.rng.randint(9, 15 if prime else 31)}"

    def reload(self, reg):
        size = self.xlen // 8
        op = "lw" if size == 4 else "ld"
        offset = self.reload_index * size
        self.reload_index = (self.reload_index + 1) % len(self.values)
        self.emit([f"{op} {reg}, {offset}(x7)"], 1)

    def memory(self, op):
        compressed = op.startswith("c.")
        stack = op.endswith("sp")
        size = {"b": 1, "h": 2, "w": 4, "d": 8}[op.removeprefix("c.")[1]]
        base = "x2" if stack else "x8"
        if compressed:
            offset = size * self.rng.randrange(64 if stack else 32)
        else:
            offset = size * self.rng.randrange(-2048 // size, 2048 // size)
        reg = self.reg(compressed and not stack)
        return [f"{op} {reg}, {offset}({base})"]

    def branch(self, op, taken):
        # A taken branch skips the fall-through write.
        if op.startswith("c."):
            reg = self.reg(True)
            value = int(taken != (op == "c.beqz"))
            setup = f"c.li {reg}, {value}"
            branch = f"{op} {reg}, 1f"
        else:
            setup = "addi x5, x0, 1"
            if op in ("beq", "bne"):
                lhs = "x0" if taken == (op == "beq") else "x5"
                rhs = "x0"
            elif taken == (op in ("blt", "bltu")):
                lhs, rhs = "x0", "x5"
            else:
                lhs, rhs = "x5", "x0"
            branch = f"{op} {lhs}, {rhs}, 1f"
        return [setup, branch, f"addi {self.reg()}, x0, 1", "1:"], 2 if taken else 3

    def jump(self, op):
        if op in ("c.jr", "c.jalr", "jalr"):
            jump = "jalr x1, 0(x5)" if op == "jalr" else f"{op} x5"
            lines = ["la x5, 1f", jump]
            cost = 3
        else:
            lines = ["jal x1, 1f" if op == "jal" else f"{op} 1f"]
            cost = 1
        return lines + [f"addi {self.reg()}, x0, 1", "1:"], cost

    def compressed(self, op):
        rng = self.rng
        if op == "c.addi4spn":
            return f"{op} {self.reg(True)}, x2, {4 * rng.randint(1, 255)}"
        prime = op in ("c.srli", "c.srai", "c.andi", "c.sub", "c.xor", "c.or", "c.and",
                       "c.addw", "c.subw")
        reg = self.reg(prime)
        if op in ("c.slli", "c.srli", "c.srai"):
            rhs = rng.randrange(1, self.xlen)
        elif op == "c.lui":
            rhs = rng.choice(NONZERO_IMMEDIATES) & 0xfffff
        elif op in ("c.li", "c.addi", "c.addiw", "c.andi"):
            rhs = rng.choice(NONZERO_IMMEDIATES)
        else:
            rhs = self.reg(prime)
        return f"{op} {reg}, {rhs}"

    def arithmetic(self, op):
        rng = self.rng
        if op in ("fence", "fence.i", "c.nop"):
            return op
        if op.startswith("c."):
            return self.compressed(op)
        reg = self.reg()
        if op in ("lui", "auipc"):
            return f"{op} {reg}, {rng.getrandbits(20)}"
        if op in ("slli", "srli", "srai", "slliw", "srliw", "sraiw"):
            rhs = rng.randrange(32 if op.endswith("w") else self.xlen)
        elif op in ("addi", "addiw", "slti", "sltiu", "andi", "ori", "xori"):
            rhs = rng.randrange(-2048, 2048)
        else:
            rhs = self.reg()
        return f"{op} {reg}, {self.reg()}, {rhs}"

    def instruction(self, op, taken):
        if op in BRANCHES:
            return self.branch(op, taken)
        if op in JUMPS or op == "c.jal":
            return self.jump(op)
        if op == "c.addi16sp":
            offset = 16 * self.rng.choice(NONZERO_IMMEDIATES)
            return [f"c.addi16sp x2, {offset}", "addi x2, x8, 0"], 2
        if op in MEMORY or op in ("lwu", "ld", "sd", "c.ld", "c.sd", "c.ldsp", "c.sdsp"):
            return self.memory(op), 1
        return [self.arithmetic(op)], 1

    def emit(self, lines, cost):
        for line in lines:
            if line.startswith("c."):
                self.lines.extend([".option rvc", line, ".option norvc"])
            else:
                self.lines.append(line)
        self.remaining -= cost

    def fold_state(self):
        """Leave a checksum of the registers in ra and of the buffer in sp.

        Athrill prints both at the end of every run, so runs without a trace
        (the fast execution paths) can be compared with the traced run.
        """
        load, size = ("lw", 4) if self.xlen == 32 else ("ld", 8)
        self.lines.append("li x5, 0x01000193")
        for reg in range(7, 32):
            self.lines.extend(["mul x1, x1, x5", f"xor x1, x1, x{reg}"])
        self.lines.extend([
            "la x6, buffer", "li x7, 4096", "add x7, x6, x7", "li x2, 0",
            f"1: {load} x8, 0(x6)", "mul x2, x2, x5", "xor x2, x2, x8",
            f"addi x6, x6, {size}", "bne x6, x7, 1b",
        ])

    def generate(self, count):
        self.lines = [
            '#include "riscv_test.h"', ".section .text.init", ".globl _start",
            ".option norvc", "_start:", "la x8, buffer+2048", "addi x2, x8, 0",
            "la x7, operands",
        ]
        # Count the executed test body. Each non-relaxed la takes two instructions.
        self.remaining = count
        for reg in range(9, 32):
            if not self.remaining:
                break
            self.reload(f"x{reg}")
        ops = operations(self.xlen)
        taken = self.rng.choice((True, False))
        while self.remaining:
            self.rng.shuffle(ops)
            for index, op in enumerate(ops):
                if self.remaining == 0:
                    break
                if index % 5 == 0:
                    self.reload(self.reg())
                lines, cost = self.instruction(op, taken)
                if cost <= self.remaining:
                    self.emit(lines, cost)
                    if op in BRANCHES:
                        taken = not taken
        self.fold_state()
        self.lines.extend(["la x6, tohost", "addi x5, x0, 1"])
        # HTIF consumes a 64-bit command, written in two halves on RV32.
        if self.xlen == 32:
            self.lines.extend(["sw x5, 0(x6)", "sw x0, 4(x6)"])
        else:
            self.lines.append("sd x5, 0(x6)")
        self.lines.append("1: j 1b")
        self.lines.extend([
            ".data", "RVTEST_DATA_BEGIN", ".balign 8", "buffer:", ".zero 4096",
            "operands:",
        ])
        directive = ".word" if self.xlen == 32 else ".dword"
        mask = (1 << self.xlen) - 1
        self.lines.extend(f"{directive} {v & mask:#x}" for v in self.values)
        self.lines.append("RVTEST_DATA_END")
        return "\n".join(self.lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xlen", type=int, choices=(32, 64), required=True)
    parser.add_argument("--seed", type=int, required=True)
    parser.add_argument("--count", type=int, required=True, help="executed body instructions")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.count < 1:
        parser.error("--count must be positive")
    args.out.write_text(Program(args.xlen, args.seed).generate(args.count))


if __name__ == "__main__":
    main()
