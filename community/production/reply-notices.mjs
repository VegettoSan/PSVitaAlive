// The same authenticated Vita activity request can opt in, without polling,
// another D1 round trip, or any change to the legacy activity response.
const MAX_ROWS=20;
const SCAN_CAP=81;
const cursorPattern=/^(0|[1-9][0-9]{0,15})$/;
export const replySeenCursor=raw=>typeof raw==="string"&&cursorPattern.test(raw)&&
 Number.isSafeInteger(Number(raw))&&Number(raw)>0?Number(raw):null;
export const storeReplySeen=`INSERT INTO accounts_reply_notice_seen(recipient_id,seen_cursor)
 SELECT e.recipient_id,e.cursor FROM accounts_reply_notice_events e
 WHERE e.cursor=? AND e.recipient_id=?
 ON CONFLICT(recipient_id) DO UPDATE SET seen_cursor=excluded.seen_cursor
 WHERE excluded.seen_cursor>accounts_reply_notice_seen.seen_cursor`;
export function replyAfter(request,user){
 const raw=request.headers.get("X-PSVA-Reply-Cursor");
 if(raw===null||!cursorPattern.test(raw)||!Number.isSafeInteger(Number(raw)))return null;
 return request.headers.get("X-PSVA-Reply-Account")===user.user_id?Number(raw):0;
}
// Limit the recipient's covering-index range *before* visibility joins. Every
// joined row is resolved by primary key, and no comment bodies are selected.
export const replyNoticeProjection=`,(WITH edges AS MATERIALIZED (
  SELECT cursor,reply_id FROM accounts_reply_notice_events
  WHERE recipient_id=u.id AND cursor>? ORDER BY cursor DESC LIMIT ${SCAN_CAP}
 ), visible AS (
  SELECT e.cursor, r.app_id, p.id AS comment_id, ru.display_name AS author_name
  FROM edges e JOIN comments r ON r.id=e.reply_id AND r.status='visible'
  JOIN comments p ON p.id=r.parent_comment_id AND p.app_id=r.app_id
   AND p.user_id=u.id AND p.status='visible' AND p.parent_comment_id IS NULL
  JOIN users ru ON ru.id=r.user_id AND ru.status='active'
  JOIN apps a ON a.id=r.app_id AND a.active=1
  WHERE r.user_id<>u.id
  ORDER BY e.cursor DESC LIMIT ${MAX_ROWS+1}
 ) SELECT json_object('scanned',(SELECT count(*) FROM edges),
  'rows',json_group_array(json_object('cursor',cursor,'app_id',app_id,
   'comment_id',comment_id,'author_name',author_name))) FROM visible) AS reply_notice_rows`;

// Shared mode reads one indexed account row and a bounded forward range in
// the same activity query. Never skip older visible replies beyond this page.
export const sharedReplyNoticeProjection=replyNoticeProjection
 .replace("WITH edges AS MATERIALIZED",`WITH seen AS MATERIALIZED (
  SELECT COALESCE((SELECT seen_cursor FROM accounts_reply_notice_seen WHERE recipient_id=u.id),0) AS cursor
 ), edges AS MATERIALIZED`)
 .replace("cursor>? ORDER BY cursor DESC","cursor>(SELECT cursor FROM seen) ORDER BY cursor ASC")
 .replace("ORDER BY e.cursor DESC","ORDER BY e.cursor ASC")
 .replace("'scanned',(SELECT count(*) FROM edges)",`'scanned',(SELECT count(*) FROM edges),
  'seen_cursor',(SELECT cursor FROM seen),'scan_end',(SELECT max(cursor) FROM edges)`);

export function replyNotices(account,after,encoded,shared=false){
 const {scanned,rows,seen_cursor,scan_end}=JSON.parse(encoded);
 const grouped=new Map();
 for(const {app_id,comment_id,author_name} of rows.slice(0,MAX_ROWS)){
  const item=grouped.get(comment_id);
  if(item)item.count++;
  else grouped.set(comment_id,{app_id,comment_id,author_name,count:1});
 }
 if(shared){
  if(!Number.isSafeInteger(seen_cursor)||seen_cursor<0)throw Error("Missing reply seen state");
  const end=rows.length>MAX_ROWS?rows[MAX_ROWS-1].cursor:(scan_end??seen_cursor);
  return {account_id:account,cursor:String(end),seen_cursor:String(seen_cursor),protocol:2,
   more:rows.length>MAX_ROWS||scanned===SCAN_CAP,items:[...grouped.values()]};
 }
 return {account_id:account,cursor:String(rows[0]?.cursor??after),
  more:rows.length>MAX_ROWS||scanned===SCAN_CAP,items:[...grouped.values()]};
}
