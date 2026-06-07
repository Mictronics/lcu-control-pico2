from pathlib import Path
import subprocess

Import("env")

if env.IsIntegrationDump():
    Return()

project_dir = Path(env.subst("$PROJECT_DIR"))

pio_dir = project_dir / "src"
generated_dir = project_dir / "include" / "generated"
generated_dir.mkdir(parents=True, exist_ok=True)

PIOASM = Path.home() / ".platformio/packages/tool-pioasm-rp2040-earlephilhower/pioasm"

for pio_file in pio_dir.glob("*.pio"):
    output = generated_dir / f"{pio_file.stem}.h"

    print(f"PIOASM: {pio_file.name} -> {output.name}")

    subprocess.check_call([
        PIOASM,
        str(pio_file),
        str(output)
    ])