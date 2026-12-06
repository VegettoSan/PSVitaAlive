// Sparse public aggregates only. No user IDs, comment bodies, or per-user votes.
// Format 1 is kept byte-compatible for released clients.
const MAX_ROWS=4096,MAX_BYTES=384*1024;
async function readRankingRows(db,query,version,shared=false){
 const withComments=version===2;
 const commentColumn=withComments?",s.comments_count AS comments":"";
 const legacyPredicate="a.title_id NOT LIKE 'catalog:%' AND (s.downloads_completed>0 OR v.votes>0)";
 const legacyColumn=shared?",("+legacyPredicate+") AS legacy":"";
 const predicate=withComments?"(s.downloads_completed>0 OR v.votes>0 OR s.comments_count>0)":
  legacyPredicate;
 // Start from the sparse activity set instead of traversing every catalog entry.
 // The optional partial index speeds up its first branch, but is not required.
 return query(db,`WITH vote AS (
  SELECT r.app_id, COUNT(*) AS votes, SUM(COALESCE(h.ticks,r.score*2)) AS ticks
  FROM ratings r JOIN users u ON u.id=r.user_id AND u.status='active'
  LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
  GROUP BY r.app_id), candidates AS (
  SELECT app_id FROM app_stats WHERE downloads_completed>0 OR comments_count>0
  UNION SELECT app_id FROM vote)
  SELECT a.id,COALESCE(v.votes,0) AS votes,COALESCE(v.ticks,0) AS ticks,s.downloads_completed AS downloads${commentColumn}${legacyColumn}
  FROM candidates c
  CROSS JOIN apps a ON a.id=c.app_id
  CROSS JOIN app_stats s ON s.app_id=c.app_id
  LEFT JOIN vote v ON v.app_id=a.id
  WHERE a.active=1 AND ${predicate}
  ORDER BY a.id LIMIT ${MAX_ROWS+1}`);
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
