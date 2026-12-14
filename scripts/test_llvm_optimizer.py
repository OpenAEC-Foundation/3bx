"""Exercise optimizer replay independently of DynLex syntax and inference."""

import os
from pathlib import Path
import subprocess
import sys

project = Path(sys.argv[1]).resolve()
executable = project / "build" / ("dynlex_llvm_optimizer_test.exe" if os.name == "nt"
                                else "dynlex_llvm_optimizer_test")
subprocess.run([str(executable)], cwd=project, check=True)
