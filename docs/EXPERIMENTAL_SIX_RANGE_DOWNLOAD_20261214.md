# Experimental six-range downloads

**Branch:** `test/parallel-download-6-parts`  
**Base:** `main` at the branch creation commit  
**Purpose:** Build a test-only PS Vita client whose eligible large HTTP(S) downloads use six byte ranges.

## Transfer policy

- Under 1 MiB: existing serial download path.
- 1 MiB to under 8 MiB: two ranges.
- 8 MiB and above: six ranges.
- The specifically validated Sony PSP HTTP route remains at two ranges.
- Existing two- and four-range checkpoints remain supported. When a matching checkpoint exists for the same authoritative size and segmented mode, the downloader resumes using the checkpoint's original part count and boundaries.
- New six-range segments use a 384 KiB per-stream write buffer (up to 2.25 MiB total buffer memory) and request 128 KiB libcurl receive chunks.

## Throughput tuning (test-only)

- The multi-transfer loop now waits for socket activity with `curl_multi_poll` (libcurl 7.66+) using a 50 ms maximum wait, instead of sleeping for a fixed 25 ms between `curl_multi_perform` calls. Older libcurl versions use `curl_multi_wait` with a bounded no-descriptor fallback.
- The libcurl receive buffer request is 128 KiB; each active range uses a 384 KiB staging buffer. Six streams reserve at most 2.25 MiB for these staging buffers.
- These changes target client-side scheduling and storage-write overhead. They do not alter segment count/boundaries, retry policy, range validation, checkpoint identity, or ZIP/VPK extraction/assembly behaviour. They cannot prevent throughput changes caused by Archive.org, Wi-Fi conditions, or the user's storage device.

## Compatibility surface

The six-part layout is propagated through checkpoint validation, range files `.range1` through `.range5`, ordered finalization, segmented ZIP/VPK reading, manual ZIP recovery as `.001` through `.006`, and Storage Maintenance inventory/deletion. Non-segmented payloads continue to be joined into one file. Existing HTTP 206, Content-Range, ETag/Last-Modified, integrity, cancellation, pause/resume, storage-space and serial fallback checks remain in place.

## Validation required

The CI workflow runs host policy tests and the VitaSDK client build and uploads the VPK as `PSVitaAlive-six-part-test-<commit>`. CI success proves compilation and host policy tests; it does not prove that six connections are faster or stable on every provider or on physical hardware.

On a PS Vita, compare the same large direct-download source used for the four-part baseline. Record total time to completed/verified download, reported average speed, finalization time, and any network/storage errors. Also verify pause/resume, cancellation, ZIP/VPK installation, saved ZIP recovery, and ordinary one-/two-/four-part legacy checkpoint compatibility. Do not publish this experimental build as a stable release.
