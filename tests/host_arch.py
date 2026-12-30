"""tests/host_arch.sh for the Python harnesses: the host's target, the targets
it runs natively and how MCC's code links there, from the one shell
implementation."""
import subprocess
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "host_arch.sh"


def _shell(command, *arguments):
    """(exit status, words printed) of `command` run after sourcing the script."""
    result = subprocess.run(["bash", "-c", '. "$0" && ' + command, str(SCRIPT), *arguments], capture_output=True, text=True)
    return result.returncode, result.stdout.split()


def host_arch():
    """The host's -arch name, or "" when ANVIL has no target for it."""
    words = _shell('echo "$host_arch"')[1]
    return words[0] if words else ""


def host_runs(arch):
    """The host C compiler's flags that build `arch` programs the host runs, or None when it does not run them."""
    status, words = _shell('host_runs "$1"', arch)
    return words if status == 0 else None


def mcc_link_flags(arch, mcc_flags=""):
    """The host C compiler's flags that link MCC's code for `arch` compiled with `mcc_flags`."""
    return _shell('mcc_link_flags "$1" "$2"', arch, mcc_flags)[1]
