"""Makes user/files/manual.txt: what `man` shows and the shell offers with Tab.

The pages are the comments at the top of the programs' sources, so there is
one place to change. Run it after changing one of those (smoke.py complains
if that was forgotten). For what is part of the shell see BUILT_IN below.
"""
import glob, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

BUILT_IN = {
    "alias": "a short name for a command: alias ll='ls -l'\nalias alone lists them; keep them in ~/.shrc.",
    "bg": "let a stopped job go on without the terminal: bg, bg %2\nSee also jobs and fg.",
    "break": "leave a loop (break 2: two of them)",
    "cd": "go to another folder: cd Documents, cd .. (one up), cd (home), cd - (back)",
    "command": "run a program or built-in command, never a function of that name\n-v  say what it is",
    "continue": "go on with the loop's next turn",
    "echo": "print words\n-n  no new line at the end   -e  \\n, \\t and such count as what they stand for",
    "eval": "run words as a command",
    "exec": "run a program in the shell's place, or (without one) change where its output goes",
    "exit": "leave the shell: exit, or exit 3 to say how it went",
    "export": "make a variable known to programs: export NAME=value",
    "fg": "let a job go on in front: fg, fg %2, or only %2\nCtrl+Z stops the program in front; jobs lists them.",
    "getopts": "take a script's options apart: while getopts ab:c name; do ... done",
    "history": "the commands typed before; they are kept in ~/.history\nUsage: history [N | WORD]\n  -c  forget them all\nA line that begins with a space is not kept. Ctrl+R searches them;\n!! is the last one, !12 number 12, !ls the last that began with ls.",
    "jobs": "programs in the background, and those stopped with Ctrl+Z\n-p  only their process IDs\n%1 is the first, %+ the latest, %- the one before, %name by name: for fg, bg, kill and wait.",
    "kill": "end programs: kill 123, kill %1, kill -9 123\nUsage: kill [-SIGNAL] PROCESS or %JOB...\n-l  list the signals   -9  at once, without asking   -STOP  stop for now   -CONT  go on   -INT  as Ctrl+C does",
    "let": "reckon: let i=i+1",
    "local": "a variable that only this function has",
    "printf": "print by a pattern: printf '%5d %s\\n' 12 apples",
    "read": "read a line into variables: read name\n-r  \\ is only a \\   -p  TEXT to ask with",
    "readonly": "a variable that cannot be changed",
    "return": "leave a function",
    "set": "variables and options of the shell: set NAME=value, set -e\n-e  end at the first command that fails   -u  a variable that is not set is an error   -x  show each command\n-C  > does not replace files   -o pipefail  a pipeline fails if any part does",
    "shift": "drop the first argument",
    "source": "run the commands of a file in this shell: source file",
    "test": "is it true? test -f file, or [ -f file ]\n-f  a file   -d  a folder   -e  anything there   -s  not empty   -r  readable   -w  writable   -x  a program\n-z  an empty text   -n  not empty   and = != -eq -ne -lt -le -gt -ge ! -a -o",
    "trap": "commands to run at a signal, or when the shell ends: trap 'rm tmp' EXIT",
    "type": "what a name stands for",
    "umask": "which rights new files do not get",
    "unalias": "forget an alias",
    "unset": "forget a variable",
    "wait": "wait for programs in the background: wait, wait %1",
}


def page(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    if not text.startswith("/*") or "*/" not in text:
        return None
    lines = text[2:text.index("*/")].rstrip().split("\n")
    lines[0] = lines[0].strip()
    rest = [line.rstrip() for line in lines[1:]]
    indent = min((len(line) - len(line.lstrip()) for line in rest if line.strip()), default=0)
    return "\n".join([lines[0]] + [line[indent:] for line in rest]).rstrip()


def manual():
    pages = {}
    for path in glob.glob(os.path.join(ROOT, "user", "programs", "*.c")):
        name = os.path.basename(path)[:-2]
        text = page(path)
        if not text:
            continue
        text = re.sub(r"^%s(\.exe)?\s+-\s+" % re.escape(name), "", text)
        pages[name] = text
    for name, text in BUILT_IN.items():
        pages[name] = text + "\n(It is part of the shell.)"
    return "".join(f"#### {name}\n{pages[name]}\n\n" for name in sorted(pages))


def path():
    return os.path.join(ROOT, "user", "files", "manual.txt")


if __name__ == "__main__":
    with open(path(), "w", encoding="utf-8", newline="\n") as f:
        f.write(manual())
    print(len(manual()), "bytes")
