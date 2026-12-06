// Sparse public aggregates only. No user IDs, comment bodies, or per-user votes.
// Format 1 is kept byte-compatible for released clients.
const MAX_ROWS=4096,MAX_BYTES=384*1024;
async function readRankingRows(db,query,version,shared=false){
 const withComments=version===2;
 const comments=withComments?",s.comments_count AS comments":"";
 const homebrew="a.title_id NOT LIKE 'catalog:%'";
 const rankedLegacy=shared?",("+homebrew+") AS legacy":"";
 const statsLegacy=shared?",("+homebrew+" AND s.downloads_completed>0)":"";
 const active="(s.downloads_completed>0 OR s.comments_count>0)";
 // Read app_stats directly for unvoted entries instead of building a
 // deduplicated list and looking the same rows up again. The two branches
 // are disjoint; both still require active apps and their app_stats row.
 return query(db,`WITH vote AS (
  SELECT r.app_id, COUNT(*) AS votes, SUM(COALESCE(h.ticks,r.score*2)) AS ticks
  FROM ratings r JOIN users u ON u.id=r.user_id AND u.status='active'
  LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
  GROUP BY r.app_id)
  SELECT a.id AS id,v.votes,v.ticks,s.downloads_completed AS downloads${comments}${rankedLegacy}
  FROM vote v
  CROSS JOIN app_stats s ON s.app_id=v.app_id
  CROSS JOIN apps a ON a.id=s.app_id
  WHERE a.active=1${withComments?"":" AND "+homebrew}
  UNION ALL
  SELECT a.id,0,0,s.downloads_completed${comments}${statsLegacy}
  FROM app_stats s
  CROSS JOIN apps a ON a.id=s.app_id
  WHERE ${active} AND a.active=1${withComments?"":" AND "+homebrew+" AND s.downloads_completed>0"}
   AND NOT EXISTS (SELECT 1 FROM vote v WHERE v.app_id=s.app_id)
  ORDER BY id LIMIT ${MAX_ROWS+1}`);
}

function serializeRanking(rows,version){
 const withComments=version===2;
 if(rows.length>MAX_ROWS)throw Error("Catalog ranking too large");
 let body=withComments?"PSVA-RANKINGS-2\n":"PSVA-RANKINGS-1\n";
 for(const row of rows){
  if(!/^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/.test(row.id)||
     ![row.votes,row.ticks,row.downloads,...(withComments?[row.comments]:[])].every(n=>Number.isSafeInteger(n)&&n>=0&&n<=0xffffffff)||
     row.ticks<row.votes||row.ticks>10*row.votes)throw Error("Invalid catalog ranking");
  const score=row.votes?Math.round(50*row.ticks/row.votes):0;
  body+=`${row.id}\t${score}\t${row.votes}\t${row.downloads}${withComments?`\t${row.comments}`:""}\n`;
  if(body.length>MAX_BYTES)throw Error("Catalog ranking too large");
 }
 return body;
}


export async function catalogRankings(db,query,version=1){
 return serializeRanking(await readRankingRows(db,query,version),version);
}

export async function catalogRankingPair(db,query){
 const rows=await readRankingRows(db,query,2,true);
 // If format 2 exceeds its own limit, format 1 still has its separate SQL limit.
 if(rows.length>MAX_ROWS)return [null,null];
 const encode=(items,version)=>{
  try{return serializeRanking(items,version);}catch{return null;}
 };
 return [encode(rows.filter(r=>r.legacy===1),1),encode(rows,2)];
}

