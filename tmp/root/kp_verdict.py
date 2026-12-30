import sys,zipfile,re,os
f=sys.argv[1]; name=sys.argv[2] if len(sys.argv)>2 else os.path.basename(f)
try:
    z=zipfile.ZipFile(f); t=max((z.read(x) for x in z.namelist()),key=len).decode('utf-8','replace')
except Exception as e:
    print("KP %s UNREADABLE %s"%(name,e)); sys.exit(0)
t2=re.sub(r"<[0-9]+>\[\s*[\d.]+\]\s*","",t); t2=re.sub(r"\[\d+:\s*\S+:\d+\]","",t2)
fa=re.search(r"virtual address ([0-9a-f]+)",t); fa=fa.group(1) if fa else "none"
wr=re.search(r"WnR = (\d)",t); wr=wr.group(1) if wr else "?"
i=t2.find("pc :"); pc=t2[i:i+34].replace("\n"," ") if i>0 else ""
landed = fa.endswith("dead0000")
print("KP %s fault=%s WnR=%s %s"%(name[:44],fa,wr,pc))
print(("★★★ LANDED  fault=dead0000 ← erase 已执行（写原语落地）") if landed
      else ("not-landed  fault=%s pc=%s"%(fa,pc[pc.find("pc :")+5:pc.find("pc :")+30] if pc else "?")))
open("tmp/root/LAND_STATS","a").write("%s %s %s %s\n"%("LANDED" if landed else "notlanded",fa,wr,name))
