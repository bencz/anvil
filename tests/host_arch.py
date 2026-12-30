"""tests/host_arch.sh for the Python harnesses: the targets the host runs
natively and how MCC's code links there, from the one shell implementation."""
import subprocess
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "host_arch.sh"


def _shell(command, *arguments):
    """(exit status, words printed) of `command` run after sourcing the script."""
    # host_arch_dir as a POSIX path: dirname of a Windows path would not give it.
    script = 'host_arch_dir="$0"; . "$host_arch_dir/host_arch.sh" && ' + command
    result = subprocess.run(["bash", "-c", script, SCRIPT.parent.as_posix(), *arguments], capture_output=True, text=True)
    return result.returncode, result.stdout.split()


def host_runs(arch):
    """The host C compiler's flags that build `arch` programs the host runs, or None when it does not run them."""
    status, words = _shell('host_runs "$1"', arch)
    return words if status == 0 else None


def mcc_link_flags(mcc, mcc_flags):
    """The host C compiler's flags that link the code `mcc` compiles with `mcc_flags` (a string, -arch= included)."""
    return _shell('mcc_link_flags "$1" "$2"', str(mcc), mcc_flags)[1]
