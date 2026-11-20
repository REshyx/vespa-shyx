"""Compare real serial/SMP filter outputs, including ordered sample coordinates."""
import subprocess
import sys


def result(executable, threads):
    run = subprocess.run([executable, str(threads)], capture_output=True, text=True, check=True)
    values = [line for line in run.stdout.splitlines() if line.startswith("RESULT ")]
    if len(values) != 1:
        raise RuntimeError(f"Missing result in {executable}: {run.stdout}\n{run.stderr}")
    return values[0]


serial = result(sys.argv[1], 1)
smp = result(sys.argv[2], 1)
smp4 = result(sys.argv[2], 4)
if serial != smp or serial != smp4:
    raise AssertionError(f"Serial/SMP differs:\n{serial}\n{smp}\n{smp4}")
print(serial)
print("PASS serial/SMP ordered sampling and full Clebsch wave function agree (fresh 1/4-thread processes)")
