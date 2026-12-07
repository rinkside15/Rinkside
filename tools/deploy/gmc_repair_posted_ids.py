# Repairs GM Connected leagues a 0.32.5-or-older client damaged by posting players under its custom roster save's ids
# (documentation/online/gm-connected.md). Stop nhl-match first: the store caches leagues.
# usage: gmc_repair_posted_ids.py DB LEAGUE... [--snapshot LEAGUE]... [--apply]
#   --snapshot: that league's unfinished advance snapshot predates the damage; restore it (the server's "restore").
import sqlite3,json,gzip,io,collections,sys
args=sys.argv[1:]; db=args.pop(0); apply="--apply" in args
snap=[int(args[i+1]) for i,a in enumerate(args) if a=="--snapshot"]
leagues=[int(a) for i,a in enumerate(args) if a.isdigit() and (i==0 or args[i-1]!="--snapshot")]
c=sqlite3.connect(db)
PAR=('rosterStatus','jerseys','playerStyles','isCaptain','isAssistant')
def tplayers(t):
  p=t["players"]; return {int(k):v for k,v in p.items()} if isinstance(p,dict) else {int(v["bio"]["playerId"]):v for v in p}
off=tplayers(json.load(gzip.open("/opt/nhl/match/gmc-template.json.gz")))
cust={p:tplayers(json.load(gzip.GzipFile(fileobj=io.BytesIO(b)))) for p,b in c.execute("select persona,template from gmc_custom_rosters")}
dumps=lambda d: json.dumps(d,ensure_ascii=False,separators=(", ",": "))
def put(L,coll,key,doc): c.execute("update gmc_docs set doc=? where league=? and coll=? and key=?",(dumps(doc),L,coll,str(key)))

for L in snap:
 if c.execute("select 1 from gmc_tick_info where league=?",(L,)).fetchone():
  info=c.execute("select info from gmc_tick_info where league=?",(L,)).fetchone()[0]
  for t in ("docs","states"):
    c.execute(f"delete from gmc_{t} where league=?",(L,)); c.execute(f"insert into gmc_{t} select * from gmc_tick_{t} where league=?",(L,)); c.execute(f"delete from gmc_tick_{t} where league=?",(L,))
  c.execute("update gmc_leagues set info=? where id=?",(info,L)); c.execute("delete from gmc_tick_info where league=?",(L,))
  print(f"{L}: restored from the advance snapshot")

def tteams_of(t):
  x=t["teams"]; return {int(k):v for k,v in x.items()} if isinstance(x,dict) else {int(v["teamId"] if "teamId" in v else v["roster"]["teamId"]):v for v in x}
tplt={}
offt=tteams_of(json.load(gzip.open("/opt/nhl/match/gmc-template.json.gz")))
custt={p:tteams_of(json.load(gzip.GzipFile(fileobj=io.BytesIO(b)))) for p,b in c.execute("select persona,template from gmc_custom_rosters")}
for L in leagues:
  commish=[json.loads(d)["personaid"] for (d,) in c.execute("select doc from gmc_members where league=?",(L,)) if json.loads(d)["role"]=="commish"][0]
  tpl=cust.get(commish,off); tplt[L]=custt.get(commish,offt)
  docs={int(k):json.loads(d) for k,d in c.execute("select key,doc from gmc_docs where league=? and coll='players'",(L,))}
  by=collections.defaultdict(list)
  for k,d in docs.items(): b=d["bio"]; by[(b["firstname"],b["lastname"],b.get("worldPlayerID"))].append(k)
  pairs={n[2]:[k for k in ks if k!=n[2]][0] for n,ks in by.items() if len(ks)>1}
  T={docs[p]["bio"]["teamID"] for p in pairs}-{-1}
  m=lambda i: pairs.get(i,i)
  teams={int(k):json.loads(d) for k,d in c.execute("select key,doc from gmc_docs where league=? and coll='teams'",(L,))}
  onteam={}
  for t in sorted(T):
    r=teams[t]["roster"]; ids=r["playerID"]
    keep=[]; seen={}
    for i,x in enumerate(ids):
      y=m(x)
      if y in seen:  # the posted entry wins: it carries the lines and jersey the player set
        if x in pairs: keep[seen[y]]=i
        continue
      seen[y]=len(keep); keep.append(i)
    for k in ("playerID",)+PAR:
      if isinstance(r.get(k),list) and len(r[k])==len(ids): r[k]=[(m(r[k][i]) if k=="playerID" else r[k][i]) for i in keep]
    r["numPlayers"]=len(r["playerID"])
    for k,v in r.items():
      if k not in ("numPlayers","teamId","playerID")+PAR and isinstance(v,int): r[k]=m(v)
    for i in r["playerID"]: onteam.setdefault(i,[]).append(t)
    print(f"{L}: team {t} roster {len(ids)} -> {len(r['playerID'])}")
  # a player left on two rosters stays on the team his league record names
  for i,ts in onteam.items():
    if len(ts)>1:
      stay=docs[i]["bio"]["teamID"] if docs[i]["bio"]["teamID"] in ts else ts[0]
      for t in ts:
        if t==stay: continue
        r=teams[t]["roster"]; j=r["playerID"].index(i)
        for k in ("playerID",)+PAR:
          if isinstance(r.get(k),list) and len(r[k])==len(r["playerID"]) and k!="playerID": r[k].pop(j)
        r["playerID"].pop(j); r["numPlayers"]=len(r["playerID"])
        for k,v in r.items():
          if k not in ("numPlayers","teamId","playerID")+PAR and v==i: r[k]=-1
      onteam[i]=[stay]; print(f"{L}: {i} was on {ts}, kept on {stay}")
  # a line slot naming a player not on the team (league 106's Montreal had every slot 0): the template's choice if he is
  # on the team, else a rostered player of the same position not yet in that slot's line group
  tteams=tplt.get(L)
  for t in T:
    r=teams[t]["roster"]; ids=r["playerID"]; tr=tteams[t]["roster"] if tteams and t in tteams else {}
    for k,v in list(r.items()):
      if k in ("numPlayers","teamId","playerID")+PAR or not isinstance(v,int) or v in ids: continue
      tv=tr.get(k)
      if tv in ids: r[k]=tv; continue
      pos=tpl.get(tv,{}).get("bio",{}).get("position")
      used={r[x] for x in r if x.split("_")[0][:2]==k.split("_")[0][:2] and isinstance(r[x],int)}
      cand=[i for i in ids if docs.get(i,{}).get("bio",{}).get("position")==pos and i not in used] or [i for i in ids if i not in used]
      if cand: r[k]=cand[0]
  stale=[(t,k,v) for t in T for k,v in teams[t]["roster"].items() if k not in ("numPlayers","teamId","playerID")+PAR and isinstance(v,int) and v>=0 and v not in teams[t]["roster"]["playerID"]]
  print(f"{L}: line slots naming a player not on that team: {stale}")
  for t in T: put(L,"teams",t,teams[t])
  for p,l in pairs.items():
    d=docs[l]; t=onteam.get(l,[d["bio"]["teamID"]])[0]
    if d["bio"]["teamID"]!=t: d["bio"]["teamID"]=t; put(L,"players",l,d)
    if p in tpl: put(L,"players",p,tpl[p])
    else: c.execute("delete from gmc_docs where league=? and coll='players' and key=?",(L,str(p)))
  n=0
  for k,d in c.execute("select key,doc from gmc_docs where league=? and coll='leaguetransaction'",(L,)).fetchall():
    j=json.loads(d)
    if j["data1"] in pairs and (j["team1Id"] in T or j["team2Id"] in T): j["data1"]=pairs[j["data1"]]; put(L,"leaguetransaction",k,j); n+=1
  print(f"{L}: {len(pairs)} players mapped back, {sum(p in tpl for p in pairs)} overwritten records restored, {n} transactions")
  left=collections.Counter((json.loads(d)["bio"]["firstname"],json.loads(d)["bio"]["lastname"],json.loads(d)["bio"].get("birthYear")) for (d,) in c.execute("select doc from gmc_docs where league=? and coll='players'",(L,)))
  print(f"{L}: same name+birth year left: {[k for k,v in left.items() if v>1][:8]}")
if apply: c.commit(); print("committed")
else: print("dry run, not committed")
