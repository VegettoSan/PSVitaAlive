# PSP / PS1 installation flow

The first-run installer keeps controller focus distinct from the draft
setting: only the focused control has an outline, while a check indicates
each chosen option. Controller directions move focus; Cross or a tap
applies a choice. Navigation and touch use the same card layout and the
installer settings are saved only by **Save and continue**.

The queue derives the format label from each step's captured install plan,
not from the current Settings screen. PlayStation packages for Adrenaline use
the selected PSP format or EBOOT for PS1. A LiveArea handoff is labeled
LiveArea. A DLC package is not labeled as an ISO or EBOOT.

## Transfers

LiveArea still uses the system handoff. Adrenaline downloads eligible PSP/PS1
PKGs through the app. For URLs on the exact Sony Zeus/Ares HTTP CDN and
retro package metadata, the client checks an exact one-byte 206 response with
a strong ETag and no redirect. It can then fetch two ranges with If-Range,
verifying the bounds, total and ETag before joining them. The staging budget
and serial fallback remain in place. Interrupted segments are reused only
after revalidation of the same resource; an incompatible checkpoint does
not contribute bytes to a new serial download. The existing HTTP transport
is not made authenticated by an ETag. Other HTTP sources do not opt in.

The PKG is joined before installation. ISO conversion then runs locally and
is independent of the transfer. In the session log, compare the HTTP
`range_total` timing with the `Adrenaline PKG unpack begin` and
`unpack returned` timestamps; measure the same title, region and storage.
