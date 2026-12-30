"""Run with python3 test/compare_sail_trace_test.py."""
import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_sail_trace import athrill_steps, compare, sail_steps


ATHRILL = """core id num=1
I hart=0 seq=0 clk=0 prv=3 pc=0000000080000000 insn=00004081
I hart=0 seq=1 clk=1 prv=3 pc=0000000080000002 insn=00004185
X hart=0 reg=3 value=0000000000000001
I hart=0 seq=2 clk=2 prv=3 pc=0000000080000004 insn=30529073
C hart=0 csr=305 value=0000000080000020
I hart=0 seq=3 clk=3 prv=0 pc=0000000080000008 insn=30200073
C hart=0 csr=300 value=0000000000000080
I hart=0 seq=4 clk=4 prv=0 pc=0000000080000010 insn=0000c004
W hart=0 addr=0000000080002000 size=4 value=0000000000000000
I hart=0 seq=5 clk=5 prv=3 pc=0000000080000012 insn=00000073
C hart=0 csr=300 value=0000000000000000
C hart=0 csr=341 value=0000000080000012
C hart=0 csr=342 value=0000000000000008
T hart=0 cause=0000000000000008 tval=0000000000000000 epc=0000000080000012
I hart=0 seq=6 clk=6 prv=3 pc=0000000080000020 insn=00332023
W hart=0 addr=0000000080001000 size=4 value=0000000000000001
EXIT for timeout(20000).
"""

SAIL = """HTIF located at 0x80001000
CSR mip (0x344) <- 0x00000080
[0] [M]: 0x80000000 (0x4081) c.li x1, 0x0
x1 <- 0x00000000
[1] [M]: 0x80000002 (0x4185) c.li x3, 0x1
x3 <- 0x00000001
[2] [M]: 0x80000004 (0x30529073) csrrw x0, mtvec, x5
CSR mtvec (0x305) <- 0x80000020
[3] [M]: 0x80000008 (0x30200073) mret
CSR mstatus (0x300) <- 0x00000080
ret-ing from M to U
[4] [U]: 0x80000010 (0xC004) c.sw x9, 0x0(x8)
mem[W,0x080002000] <- 0x00000000
[5] [U]: 0x80000012 (0x00000073) ecall
trapping from U to M to handle u-call
CSR mstatus (0x300) <- 0x00000000
CSR mcause (0x342) <- 0x00000008
CSR mtval (0x343) <- 0x00000000
CSR mepc (0x341) <- 0x80000012
[6] [M]: 0x80000020 (0x00332023) sw x3, 0x0(x6)
mem[W,0x080001000] <- 0x00000001
SUCCESS
"""


class TraceTest(unittest.TestCase):
    def check(self, ath=ATHRILL, sail=SAIL, *, limit=20, ignore_csr=False):
        output = io.StringIO()
        with redirect_stdout(output):
            count, matched = compare("test", athrill_steps(io.StringIO(ath)),
                                     sail_steps(io.StringIO(sail)), 0x80001000, limit, ignore_csr)
        return count, matched, output.getvalue()

    def test_match_through_tohost(self):
        self.assertEqual(self.check(limit=7), (7, True, ""))
        self.assertEqual(self.check(sail=SAIL + "[7] [M]: 0x80000024 (0x0001) c.nop\n"),
                         (7, True, ""))

    def test_changed_traces(self):
        cases = [
            ("x3 <- 0x00000001", "x3 <- 0x00000002", 2, "x3", "0x1", "0x2"),
            ("0x080002000", "0x080002004", 5, "stores", "0x80002000", "0x80002004"),
            ("0x00000000\n[5]", "0x0000\n[5]", 5, "stores", "0x4", "0x2"),
            ("0x00000001\nSUCCESS", "0x00000002\nSUCCESS", 7, "stores", "0x1", "0x2"),
            ("0x80000004", "0x80000006", 3, "PC", "0x80000004", "0x80000006"),
            ("0x4185", "0x4189", 2, "instruction", "0x4185", "0x4189"),
            ("[4] [U]", "[4] [M]", 5, "privilege", "0x0", "0x3"),
            ("0x00000008", "0x00000009", 6, "trap", "0x8", "0x9"),
            ("0x00000080\nret-ing", "0x00000088\nret-ing", 4, "mstatus", "0x80", "0x88"),
        ]
        for old, new, step, item, left, right in cases:
            with self.subTest(item=item, change=old):
                count, matched, report = self.check(sail=SAIL.replace(old, new, 1))
                self.assertFalse(matched)
                self.assertEqual(count, step)
                self.assertIn(f"step {step} PC 0x", report)
                headline, _, *history = report.splitlines()
                self.assertIn(item, headline)
                ath_view, sail_view = headline.split(" Sail=")
                self.assertIn(left, ath_view.split("Athrill=")[1])
                self.assertIn(right, sail_view)
                self.assertEqual(len(history), min(step - 1, 5))

    def test_missing_instruction(self):
        changed = SAIL.replace("[4] [U]: 0x80000010 (0xC004) c.sw x9, 0x0(x8)\n"
                               "mem[W,0x080002000] <- 0x00000000\n", "")
        count, matched, report = self.check(sail=changed)
        self.assertFalse(matched)
        self.assertEqual(count, 5)
        self.assertIn("PC: Athrill=0x80000010 Sail=0x80000012", report)

    def test_state_persists_when_only_one_side_writes(self):
        changed = SAIL.replace("[2] [M]", "x3 <- 0x00000001\n[2] [M]")
        self.assertTrue(self.check(sail=changed)[1])
        changed = changed.replace("0x00000001\n[2]", "0x00000000\n[2]")
        self.assertIn("x3: Athrill=0x1 Sail=0x0", self.check(sail=changed)[2])

    def test_initial_state_unknown_until_both_write(self):
        changed = SAIL.replace("x1 <- 0x00000000", "x1 <- 0x00000001")
        self.assertTrue(self.check(sail=changed)[1])
        ath = ATHRILL.replace("I hart=0 seq=1", "X hart=0 reg=1 value=0000000000000002\nI hart=0 seq=1")
        self.assertIn("x1: Athrill=0x2 Sail=0x1", self.check(ath=ath, sail=changed)[2])

    def test_repeated_cause_without_athrill_trap_line(self):
        ath = ATHRILL.replace("I hart=0 seq=6", """I hart=0 seq=6 clk=6 prv=3 pc=0000000080000016 insn=00000073
C hart=0 csr=341 value=0000000080000016
C hart=0 csr=343 value=0000000000000000
I hart=0 seq=7""")
        sail = SAIL.replace("[6] [M]", """[6] [U]: 0x80000016 (0x00000073) ecall
trapping from U to M to handle u-call
CSR mcause (0x342) <- 0x00000008
CSR mtval (0x343) <- 0x00000000
CSR mepc (0x341) <- 0x80000016
[7] [M]""")
        self.assertEqual(self.check(ath=ath, sail=sail), (8, True, ""))
        changed = sail.replace("0x80000016\n[7]", "0x80000018\n[7]")
        self.assertIn("trap", self.check(ath=ath, sail=changed)[2])

    def test_ignore_csr_still_checks_traps(self):
        changed = SAIL.replace("0x00000080\nret-ing", "0x00000088\nret-ing")
        self.assertTrue(self.check(sail=changed, ignore_csr=True)[1])
        changed = changed.replace("0x00000008", "0x00000009")
        self.assertIn("trap", self.check(sail=changed, ignore_csr=True)[2])

    def test_cached_expansion(self):
        self.assertTrue(self.check(ath=ATHRILL.replace("00004185", "00100193"))[1])
        self.assertTrue(self.check(ath=ATHRILL.replace("00004081", "00000013"))[1])
        self.assertFalse(self.check(ath=ATHRILL.replace("00332023", "00332027"))[1])

    def test_fetch_fault_is_a_separate_step(self):
        fault = """
trapping from M to M to handle fetch-access-fault
CSR mcause (0x342) <- 0x00000001
CSR mtval (0x343) <- 0x00000000
CSR mepc (0x341) <- 0x00000000
"""
        steps = list(sail_steps(io.StringIO(SAIL + fault)))
        self.assertEqual(len(steps), 8)
        self.assertIsNone(steps[-1].insn)
        self.assertEqual(steps[-1].pc, 0)
        self.assertEqual(steps[-1].trap, (1, 0, 0))

    def test_eof_and_limit_before_tohost(self):
        self.assertIn("before tohost", self.check(limit=6)[2])
        self.assertIn("before tohost", self.check(sail=SAIL.split("[6]")[0])[2])
        self.assertFalse(self.check(ath=ATHRILL.split("I hart=0 seq=6")[0],
                                    sail=SAIL.split("[6]")[0])[1])


if __name__ == "__main__":
    unittest.main()
