"""Makes PC/TalNX2.mcpb, the extension for Claude Desktop. Needs the packages of PC/requirements.txt"""
import json, os, sys, zipfile
here = os.path.dirname(os.path.abspath(__file__))
pc = os.path.join(here, "..", "PC")
sys.path.insert(0, pc)
import tnx2_mcp
with open(os.path.join(here, "server", "tools.json"), "w") as f:
    json.dump(tnx2_mcp.list_tools(), f)
with zipfile.ZipFile(os.path.join(pc, "TalNX2.mcpb"), "w", zipfile.ZIP_DEFLATED) as z:
    for name in ("manifest.json", "server/index.js", "server/tools.json"):
        z.write(os.path.join(here, name), name)
