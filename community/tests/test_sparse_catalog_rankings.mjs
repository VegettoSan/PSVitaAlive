import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {DatabaseSync} from "node:sqlite";
import {catalogRankingPair,catalogRankings} from "../production/catalog-rankings.mjs";

const read=path=>readFileSync(new URL(path,import.meta.url),"utf8");
function fixture(){
 const db=new DatabaseSync(":memory:");
 db.exec("PRAGMA foreign_keys=ON");
 for(const f of ["../migrations/0001_initial.sql","../migrations/0002_comment_replies.sql","../production/accounts-schema.sql"])db.exec(read(f));
 db.exec(`
 INSERT INTO apps (id,title_id,active,catalog_revision) VALUES
  ('active-download','HOME1',1,'test'),('comment-only','HOME2',1,'test'),
  ('game-download','catalog:psvita:GAME1',1,'test'),('game-rated','catalog:psp:GAME2',1,'test'),
  ('vote-only','HOME3',1,'test'),('empty','HOME4',1,'test'),
  ('blocked-only','HOME5',1,'test'),('inactive','HOME6',0,'test'),
  ('missing-stats','HOME7',1,'test'),('both','HOME8',1,'test');
 INSERT OR IGNORE INTO app_stats(app_id) SELECT id FROM apps WHERE id<>'missing-stats';
 DELETE FROM app_stats WHERE app_id='missing-stats';
 UPDATE app_stats SET downloads_completed=11,comments_count=2 WHERE app_id='active-download';
 UPDATE app_stats SET comments_count=8 WHERE app_id='comment-only';
 UPDATE app_stats SET downloads_completed=4 WHERE app_id='game-download';
 UPDATE app_stats SET downloads_completed=99,comments_count=99 WHERE app_id='inactive';
 UPDATE app_stats SET downloads_completed=3 WHERE app_id='both';
 INSERT INTO users(id,provider,provider_subject,display_name,status) VALUES
  ('user-one','test','1','Test user one','active'),('user-two','test','2','Test user two','active'),
  ('blocked','test','3','Test blocked user','blocked');
 INSERT INTO ratings(app_id,user_id,score) VALUES
  ('game-rated','user-one',5),('vote-only','user-one',4),
  ('vote-only','user-two',5),('vote-only','blocked',1),('blocked-only','blocked',5),
  ('inactive','user-one',5),('missing-stats','user-one',3),('both','user-one',3);
 INSERT INTO beta_exact_ratings(app_id,user_id,ticks) VALUES
  ('game-rated','user-one',9),('vote-only','user-one',7);
 `);
 return db;
}

test("sparse ranking keeps both public wire formats, including old installations without the index",async()=>{
 const db=fixture();
 try{
  let sql;
  const query=async(d,s)=>{sql=s;return d.prepare(s).all();};
  const expectedV1="PSVA-RANKINGS-1\nactive-download\t0\t0\t11\nboth\t300\t1\t3\nvote-only\t425\t2\t0\n";
  const expectedV2="PSVA-RANKINGS-2\nactive-download\t0\t0\t11\t2\nboth\t300\t1\t3\t0\ncomment-only\t0\t0\t0\t8\ngame-download\t0\t0\t4\t0\ngame-rated\t450\t1\t0\t0\nvote-only\t425\t2\t0\t0\n";
  assert.equal(await catalogRankings(db,query,1),expectedV1);
  assert.equal(await catalogRankings(db,query,2),expectedV2);
  assert.deepEqual(await catalogRankingPair(db,query),[expectedV1,expectedV2]);
  let scans=0;
  assert.deepEqual(await catalogRankingPair(db,(...args)=>{scans++;return query(...args);}),[expectedV1,expectedV2]);
  assert.equal(scans,1);
  const upgrade=read("../production/accounts-catalog-rank-index.sql");
  db.exec(upgrade);
  db.exec(upgrade); // safe to run twice
  assert.equal(await catalogRankings(db,query,1),expectedV1);
  assert.equal(await catalogRankings(db,query,2),expectedV2);
  assert.deepEqual(await catalogRankingPair(db,query),[expectedV1,expectedV2]);
  assert.deepEqual(await catalogRankingPair(db,query),[expectedV1,expectedV2]);
  const plan=db.prepare("EXPLAIN QUERY PLAN "+sql).all().map(row=>row.detail);
  assert.ok(plan.some(s=>s.includes("USING INDEX idx_accounts_rank_activity")),plan.join("\n"));
  assert.ok(plan.some(s=>s.startsWith("SEARCH a USING INDEX")),plan.join("\n"));

  // Verify qualification transitions at runtime as counters change.
  db.exec("UPDATE app_stats SET downloads_completed=0 WHERE app_id='game-download';"+
          "UPDATE app_stats SET comments_count=1 WHERE app_id='empty';");
  const refreshed=await catalogRankings(db,query,2);
  assert.match(refreshed,/^empty\t0\t0\t0\t1$/m);
  assert.doesNotMatch(refreshed,/^game-download\t/m);
 }finally{db.close();}
});

test("oversized V2 does not apply its row cap to the legacy ranking",async()=>{
 const rows=Array.from({length:4097},(_,i)=>({id:"game-"+i,votes:0,ticks:0,downloads:1,comments:0,legacy:0}));
 assert.deepEqual(await catalogRankingPair(null,async()=>rows),[null,null]);
 assert.equal(await catalogRankings(null,async()=>[],1),"PSVA-RANKINGS-1\n");
 await assert.rejects(catalogRankings(null,async()=>rows,2),/too large/);
});

