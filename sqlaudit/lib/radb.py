"""tiny parser for rAthena item_db_*.yml: id -> dict(aegis,name,type,script,slots,...)"""
import re,glob
def load(root="ra_full/rathena/db/re"):
    db={}
    for f in sorted(glob.glob(root+"/item_db_*.yml")):
        cur=None; key=None; block=[]
        for line in open(f,encoding="utf-8"):
            m=re.match(r"  - Id: (\d+)",line)
            if m:
                if cur and key=="Script": cur["script"]="\n".join(block)
                cur={"id":int(m.group(1)),"file":f.split("/")[-1]}; db[cur["id"]]=cur; key=None; continue
            if cur is None: continue
            m=re.match(r"    (\w+):\s*(.*)$",line)
            if m:
                if key=="Script": cur["script"]="\n".join(block)
                key=m.group(1); v=m.group(2).strip()
                if key=="Script": block=[]
                else: cur[key.lower()]=v
                continue
            if key=="Script" and line.startswith("      "): block.append(line.strip())
        if cur and key=="Script": cur["script"]="\n".join(block)
    return db
