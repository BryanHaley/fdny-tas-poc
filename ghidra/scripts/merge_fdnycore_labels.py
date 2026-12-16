"""Merge FDNYCore's Ghidra XML exports (RichardFranksComputer/fdny-tas, ghidra/export/)
into this project: function names, labels, comments, data types and references.

Our own names win where both projects named the same address; FDNYCore's name is
then kept as a plate comment ("FDNYCore: <name>"), so nothing is lost.

Usage (Ghidra must not have the project open; pyghidra-mcp keeps it open):
  C:/Apps/pyghidra-mcp-venv/Scripts/python.exe merge_fdnycore_labels.py
      <project dir> <project name> <fdny-tas checkout>
"""
import os
import sys

import pyghidra

GHIDRA = os.environ.get("GHIDRA_INSTALL_DIR", "C:/Apps/ghidra_12.2_PUBLIC")
project_dir, project_name, ref = sys.argv[1], sys.argv[2], sys.argv[3]
PROGRAMS = {
    "FDNYFirefighter.exe": "FDNYFirefighter.exe.xml",
    "Genesis.dll": "Genesis.dll.xml",
    "D3DDrv.dll": "D3DDrv.dll.xml",
}

pyghidra.start(install_dir=GHIDRA)

from java.io import File  # noqa: E402
from ghidra.base.project import GhidraProject  # noqa: E402
from ghidra.app.util.xml import ProgramXmlMgr, XmlProgramOptions  # noqa: E402
from ghidra.program.model.listing import CodeUnit  # noqa: E402
from ghidra.program.model.symbol import SourceType  # noqa: E402
from ghidra.util.task import TaskMonitor  # noqa: E402
import xml.etree.ElementTree as ET  # noqa: E402

project = GhidraProject.openProject(project_dir, project_name)
root = project.getProjectData().getRootFolder()
for f in root.getFiles():
    name = f.getName()
    key = next((k for k in PROGRAMS if name.startswith(k)), None)
    if not key:
        continue
    xml_path = os.path.join(ref, "ghidra", "export", PROGRAMS[key])
    program = project.openProgram("/", name, False)
    tx = program.startTransaction("Merge FDNYCore labels")
    try:
        # Names we set ourselves, before the import touches anything.
        ours = {}
        for fn in program.getFunctionManager().getFunctions(True):
            if fn.getSymbol().getSource() == SourceType.USER_DEFINED:
                ours[fn.getEntryPoint().getOffset()] = fn.getName(True)

        opts = XmlProgramOptions()
        opts.setAddToProgram(True)
        opts.setOverwriteSymbolConflicts(False)
        opts.setOverwriteDataConflicts(False)
        opts.setOverwriteReferenceConflicts(False)
        opts.setOverwriteBookmarkConflicts(False)
        opts.setOverwritePropertyConflicts(False)
        mgr = ProgramXmlMgr(File(xml_path))
        messages = mgr.read(program, TaskMonitor.DUMMY, opts)

        # Where both named a function, keep ours and record theirs.
        theirs = {}
        for el in ET.parse(xml_path).getroot().iter("FUNCTION"):
            n = el.get("NAME")
            if n and not n.startswith("FUN_"):
                theirs[int(el.get("ENTRY_POINT"), 16)] = n
        kept = 0
        af = program.getAddressFactory().getDefaultAddressSpace()
        for off, our_name in ours.items():
            fn = program.getFunctionManager().getFunctionAt(af.getAddress(off))
            if fn is None:
                continue
            if fn.getName(True) != our_name:
                fn.setName(our_name.split("::")[-1], SourceType.USER_DEFINED)
            t = theirs.get(off)
            if t and t != our_name:
                cu = program.getListing().getCodeUnitAt(fn.getEntryPoint())
                plate = cu.getComment(CodeUnit.PLATE_COMMENT) or ""
                if "FDNYCore:" not in plate:
                    cu.setComment(CodeUnit.PLATE_COMMENT, ("FDNYCore: " + t + "\n" + plate).strip())
                kept += 1
        named = sum(1 for fn in program.getFunctionManager().getFunctions(True)
                    if not fn.getName().startswith("FUN_"))
        print(f"{name}: merged {xml_path}; {named} named functions; {kept} of ours kept over FDNYCore names")
        if messages and str(messages).strip():
            print("  importer:", str(messages)[:2000])
    finally:
        program.endTransaction(tx, True)
    project.save(program)
    project.close(program)
project.close()
