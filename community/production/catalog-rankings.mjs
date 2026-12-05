// Sparse snapshot: unranked apps consume no bandwidth. No IDs for users,
// no comments, no per-user vote, and no mutation of download counters.
const MAX_ROWS=4096,MAX_BYTES=384*1024;
export async function catalogRankings(db,query){
 const rows=await query(db,`WITH vote AS (
  SELECT r.app_id, COUNT(*) AS votes, SUM(COALESCE(h.ticks,r.score*2)) AS ticks
  FROM ratings r JOIN users u ON u.id=r.user_id AND u.status='active'
  LEFT JOIN beta_exact_ratings h ON h.app_id=r.app_id AND h.user_id=r.user_id
  GROUP BY r.app_id)
  SELECT a.id,COALESCE(v.votes,0) AS votes,COALESCE(v.ticks,0) AS ticks,s.downloads_completed AS downloads
  FROM apps a JOIN app_stats s ON s.app_id=a.id
  LEFT JOIN vote v ON v.app_id=a.id
  WHERE a.active=1 AND a.title_id NOT LIKE 'catalog:%' AND (s.downloads_completed>0 OR v.votes>0)
  ORDER BY a.id LIMIT ${MAX_ROWS+1}`);
 if(rows.length>MAX_ROWS)throw Error("Catalog ranking too large");
 let body="PSVA-RANKINGS-1\n";
 for(const row of rows){
  if(!/^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/.test(row.id)||
     ![row.votes,row.ticks,row.downloads].every(n=>Number.isSafeInteger(n)&&n>=0&&n<=0xffffffff)||
     row.ticks<row.votes||row.ticks>10*row.votes)throw Error("Invalid catalog ranking");
  const score=row.votes?Math.round(50*row.ticks/row.votes):0;
  body+=`${row.id}\t${score}\t${row.votes}\t${row.downloads}\n`;
  if(body.length>MAX_BYTES)throw Error("Catalog ranking too large");
 }
 return body;
}
