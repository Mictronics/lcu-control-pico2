#!/usr/bin/env bash
# Builds one PDF from the articles linked in index.md, in that order.
# Requires pandoc (3.x) and XeLaTeX with tcolorbox, titlesec and fancyhdr:
#   sudo apt install pandoc texlive-xetex texlive-latex-extra fonts-dejavu poppler-utils
# Usage: build-pdf.sh [output.pdf]   (default: docs/user-guide/LCU-Control-User-Guide.pdf)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUTPUT="$(realpath -m "${1:-$SCRIPT_DIR/LCU-Control-User-Guide.pdf}")"
mkdir -p "$(dirname "$OUTPUT")"

for cmd in pandoc xelatex python3 pdfunite; do
  command -v "$cmd" >/dev/null 2>&1 || {
    echo "Missing dependency: $cmd" >&2
    exit 1
  }
done

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

# Merge the articles. Each title gets its file name as id, so links between
# articles become links inside the PDF. _open-questions.md is left out.
python3 - "$SCRIPT_DIR" "$WORK_DIR/combined.md" <<'PYEOF'
import re
import sys
from pathlib import Path

root, out = Path(sys.argv[1]), Path(sys.argv[2])
index = (root / "index.md").read_text()
preface = re.search(r"^# .*?\n(.*?)\n## ", index, re.S).group(1).strip()
order = re.findall(r"\]\(([a-z][a-z0-9-]*)\.md\)", index)
if not order:
    sys.exit("No article links found in index.md.")

parts = ["# Introduction {#introduction}\n\n" + preface]
for name in order:
    text = (root / f"{name}.md").read_text()
    # "Related" link lists are for browsing; the PDF has its table of contents.
    text = re.sub(r"(?ms)^## Related$.*?(?=^## |\Z)", "", text).strip()
    parts.append(re.sub(r"\A(# .*)", rf"\1 {{#{name}}}", text))

text = "\n\n".join(parts) + "\n"
text = re.sub(r"\]\([a-z0-9-]+\.md(#[a-z0-9-]+)\)", r"](\1)", text)
text = re.sub(r"\]\(([a-z0-9-]+)\.md\)", r"](#\1)", text)
out.write_text(text)
PYEOF

cat > "$WORK_DIR/style.lua" <<'LUA'
local function raw(tex) return pandoc.RawBlock("latex", tex) end

local function boxed(env, blocks)
  local out = pandoc.List({ raw("\\begin{" .. env .. "}") })
  out:extend(blocks)
  out:insert(raw("\\end{" .. env .. "}"))
  return out
end

-- Quotes become boxes: photo placeholder, open point, or plain note.
function BlockQuote(el)
  local text = pandoc.utils.stringify(el)
  local env = "notebox"
  if text:find("^📸") then env = "photobox" elseif text:find("^⚠") then env = "warnbox" end
  el = el:walk({ Str = function(s)
    if s.text:find("^📸") or s.text:find("^⚠") then return {} end
  end })
  return boxed(env, el.content)
end

-- The text fonts have no emoji; spell the warning sign out.
function Str(s)
  if s.text:find("^⚠") then return pandoc.Strong("Warning:") end
end

-- Column widths follow the longest cell, so short columns stay narrow.
function Table(tbl)
  local len = {}
  local function measure(rows)
    for _, row in ipairs(rows) do
      for i, cell in ipairs(row.cells) do
        local n = utf8.len(pandoc.utils.stringify(cell.contents))
        len[i] = math.max(len[i] or 8, math.min(n, 45))
      end
    end
  end
  measure(tbl.head.rows)
  for _, body in ipairs(tbl.bodies) do measure(body.body) end
  local total = 0
  for _, n in ipairs(len) do total = total + n end
  for i, spec in ipairs(tbl.colspecs) do tbl.colspecs[i] = { spec[1], len[i] / total } end
  return tbl
end

function CodeBlock(el) return boxed("codebox", { el }) end

function Image(el)
  el.attributes.width = "60%"
  return el
end

return {
  { BlockQuote = BlockQuote },
  { Str = Str, Table = Table, CodeBlock = CodeBlock, Image = Image },
}
LUA

cat > "$WORK_DIR/header.tex" <<'TEX'
\usepackage[most]{tcolorbox}
\usepackage{titlesec,fancyhdr,xurl,needspace,etoolbox}
% Keep a heading together with the table or steps that follow it.
\pretocmd{\section}{\needspace{14\baselineskip}}{}{}

\definecolor{accent}{HTML}{14507A}

\tcbset{guide/.style={enhanced,breakable,boxrule=0pt,frame hidden,sharp corners,
  left=10pt,right=10pt,top=6pt,bottom=6pt,before skip=10pt,after skip=10pt}}
\newtcolorbox{notebox}{guide,colback=accent!7,borderline west={3pt}{0pt}{accent}}
\newtcolorbox{warnbox}{guide,colback=orange!10,borderline west={3pt}{0pt}{orange!85!black}}
\newtcolorbox{photobox}{guide,colback=black!3,borderline={0.6pt}{0pt}{black!35,dashed},
  halign=center,top=18pt,bottom=18pt,colupper=black!60}
\newtcolorbox{codebox}{guide,colback=black!5,top=2pt,bottom=2pt}

\titleformat{\chapter}{\normalfont\huge\bfseries\color{accent}}{}{0pt}{}[\vspace{4pt}\titlerule]
\titlespacing*{\chapter}{0pt}{0pt}{18pt}
\titleformat{\section}{\normalfont\Large\bfseries\color{accent}}{}{0pt}{}
\titleformat{\subsection}{\normalfont\large\bfseries}{}{0pt}{}

\renewcommand{\arraystretch}{1.3}

\fancyhf{}
\fancyhead[L]{\small\color{black!55}LCU Control: User Guide}
\fancyfoot[C]{\small\thepage}
\renewcommand{\headrulewidth}{0.4pt}
\pagestyle{fancy}
\fancypagestyle{plain}{\fancyhf{}\fancyfoot[C]{\small\thepage}\renewcommand{\headrulewidth}{0pt}}
TEX

pandoc "$WORK_DIR/combined.md" \
  -o "$OUTPUT" \
  --pdf-engine=xelatex \
  --resource-path="$SCRIPT_DIR" \
  --lua-filter="$WORK_DIR/style.lua" \
  --include-in-header="$WORK_DIR/header.tex" \
  --toc --toc-depth=2 \
  --top-level-division=chapter \
  -V documentclass=report \
  -V papersize=a4 \
  -V geometry:margin=2.2cm \
  -V fontsize=11pt \
  -V mainfont="texgyreheros" \
  -V mainfontoptions="Extension=.otf,UprightFont=*-regular,BoldFont=*-bold,ItalicFont=*-italic,BoldItalicFont=*-bolditalic" \
  -V monofont="DejaVu Sans Mono" \
  -V monofontoptions="Scale=0.85" \
  -V colorlinks=true \
  -V linkcolor=accent \
  -V urlcolor=accent \
  -V toccolor=black \
  -M title="LCU Control User Guide" \
  -M subtitle="Remote control of a Logic Converter Unit over RS485" \
  -M author="Michael Wolf, Mictronics" \
  -M date="$(date +%d.%m.%Y)" \
  -M keywords="LCU Control, RS485, SCPI, User Guide"

# Append the schematic and PCB drawings (pdfunite is part of poppler-utils).
pdfunite "$OUTPUT" "$SCRIPT_DIR/images/lcu-control-v5-schematic.pdf" \
  "$SCRIPT_DIR/images/lcu-control-v5-pcb.pdf" "$WORK_DIR/merged.pdf"
mv "$WORK_DIR/merged.pdf" "$OUTPUT"

echo "Built $OUTPUT"
