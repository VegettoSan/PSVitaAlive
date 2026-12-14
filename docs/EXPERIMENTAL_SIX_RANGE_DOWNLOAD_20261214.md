# Experimental six-range downloads

**Branch:** `test/parallel-download-6-parts`  
**Base:** `main` at the branch creation commit  
**Purpose:** Build a test-only PS Vita client whose eligible large HTTP(S) downloads use six byte ranges.

## Transfer policy

- Under 1 MiB: existing serial download path.
- 1 MiB through 8 MiB: two ranges.
- More than 8 MiB through 128 MiB: four ranges (the previous baseline).
- More than 128 MiB: six ranges.
- The specifically validated Sony PSP HTTP route remains at two ranges, regardless of size.
- Existing two-, four- and six-range checkpoints remain supported. When a matching checkpoint exists for the same authoritative size and segmented mode, the downloader resumes using the checkpoint's original part count and boundaries, even if the current size policy would select another count.
- Each active range uses a 384 KiB write buffer; six streams reserve at most 2.25 MiB total. libcurl requests 128 KiB receive chunks.

## Throughput tuning (test-only)

- The multi-transfer loop now waits for socket activity with `curl_multi_poll` (libcurl 7.66+) using a 50 ms maximum wait, instead of sleeping for a fixed 25 ms between `curl_multi_perform` calls. Older libcurl versions use `curl_multi_wait` with a bounded no-descriptor fallback.
- The libcurl receive buffer request is 128 KiB; each active range uses a 384 KiB staging buffer. Six streams reserve at most 2.25 MiB for these staging buffers.
- These changes target client-side scheduling and storage-write overhead. The new size policy affects only fresh downloads; it does not alter the segment count/boundaries of an existing valid checkpoint, retry policy, range validation, checkpoint identity, or ZIP/VPK extraction/assembly behaviour. They cannot prevent throughput changes caused by Archive.org, Wi-Fi conditions, or the user's storage device.

## Compatibility surface

The six-part layout is propagated through checkpoint validation, range files `.range1` through `.range5`, ordered finalization, segmented ZIP/VPK reading, manual ZIP recovery as `.001` through `.006`, and Storage Maintenance inventory/deletion. Non-segmented payloads continue to be joined into one file. Existing HTTP 206, Content-Range, ETag/Last-Modified, integrity, cancellation, pause/resume, storage-space and serial fallback checks remain in place.

## Validation required

The CI workflow runs host policy tests and the VitaSDK client build and uploads the VPK as `PSVitaAlive-six-part-test-<commit>`. CI success proves compilation and host policy tests; it does not prove that six connections are faster or stable on every provider or on physical hardware.

On a PS Vita, compare the same large direct-download source used for the four-part baseline. Record total time to completed/verified download, reported average speed, finalization time, and any network/storage errors. Also verify pause/resume, cancellation, ZIP/VPK installation, saved ZIP recovery, and ordinary two-/four-/six-part checkpoint compatibility. Do not publish this experimental build as a stable release.


## Test log review — 2026-12-14

The user tested the previous six-range experimental VPK and supplied a session log. The observations were that the transfer felt faster overall and had fewer drops, but one small VPK appeared to slow sharply near completion and a later, much larger download started slowly before accelerating.

### What the log supports

- **Small VPK (Sonic Riders):** authoritative size was approximately 11,043,086 bytes. The previous policy selected six ranges (roughly 1.84 MB each). Five ranges had completed. The remaining range had received 1,733,592 of 1,840,514 bytes, leaving 106,922 bytes. The log then records `[DownloadManager] paused reason=manual`. A later curl code 42 is consistent with the transfer being aborted by the pause/callback; it is not, by itself, evidence of a server-side failure.
- The log does **not** contain sufficiently frequent per-range speed samples to prove that the server throughput itself collapsed. The visible wait can be explained by a straggler range: overall completion waits for the slowest range even after the other five finish.
- **Large Game Files payload:** approximately 1,410,364,565 bytes completed in 903,563 ms (about 15 min 04 sec). That is an observed average of approximately 1.56 MB/s (decimal), or 1.49 MiB/s. All six ranges completed and passed validation.
- These observations are encouraging, but they are not a controlled comparison against the former four-range policy. Different providers, network conditions, storage state and file sizes can affect results.

### Why the size policy changed

Six concurrent ranges can add overhead and make the final slow range more noticeable on small and medium files. The test policy therefore returns to the former four-range baseline for most downloads and reserves six ranges for files larger than 128 MiB:

| Fresh download size | Range connections |
| --- | ---: |
| Under 1 MiB | Existing serial path |
| 1 MiB through 8 MiB | 2 |
| More than 8 MiB through 128 MiB | 4 |
| More than 128 MiB | 6 |
| Validated Sony PSP HTTP route | 2 |

The thresholds use binary MiB (1 MiB = 1,048,576 bytes). The selection helper is covered at the exact 8 MiB and 128 MiB boundaries and immediately above them.

### Resume and compatibility safeguards

- A matching, valid checkpoint keeps its stored range count and original byte boundaries, even if the current size policy would choose a different count.
- Two-, four- and six-range checkpoints remain accepted.
- The validated Sony PSP HTTP route continues to force two ranges.
- The change does not intentionally alter HTTP range validation, validators, retry policy, cancellation, pause/resume semantics, ZIP/VPK segmented reading, archive assembly or extraction.
- No ZIP extraction or installation logic was changed for this tuning.

## Current experimental build

- **Branch:** `test/parallel-download-6-parts`
- **Commit:** `3a35ce7f71d545864720f4b486c37085c6583764`
- **Build workflow:** [GitHub Actions run 49359056673](https://github.com/VegettoSan/PSVitaAlive/actions/runs/49359056673)
- **Workflow result:** success. Host policy tests passed and the official VitaSDK build generated and uploaded the VPK.
- **Artifact:** `PSVitaAlive-six-part-test-3a35ce7f71d545864720f4b486c37085c6583764` (GitHub Actions artifact; expires 2026-12-28).
- **VPK SHA-256:** `22f705b1e8d442632cae743f6f8009c7ba270dd296f05a603873c0c091d6afe7`
- The VPK was verified locally as a ZIP-format VPK container, size 7,971,097 bytes.
- `main` was not modified; its observed head remained `de1e962c25f82f9a2cdc54162b10ac28d0e5e859` after this experimental commit.

## Next physical-device test

Do not merge into `main` yet. On the Vita, test fresh downloads in these groups:

1. A file just over 8 MiB and a few medium files (for example, 20–100 MiB): confirm four ranges are selected.
2. A file just over 128 MiB and one substantially larger: confirm six ranges are selected.
3. A file below or equal to 8 MiB: confirm two ranges are selected when the parallel path is eligible; under 1 MiB should remain on the existing serial path.
4. Pause and resume a transfer, preferably after at least one range has partially downloaded. Confirm it resumes using the original checkpoint geometry.
5. Verify completed VPK/ZIP downloads still install/open normally and check the log for range errors, retries, storage errors or unusual finalization delays.

For useful comparison, record source/provider, exact file size, selected range count from the log, total elapsed time, average transfer speed, time spent finalizing, and whether the transfer was paused/resumed. Compare similar files from the same provider where possible.

### Decision rule

Keep this as experimental until real-device tests show that the four-range middle tier avoids the small-file tail slowdown without regressing medium-file throughput, and that six ranges remain beneficial on very large files. Only then consider a separate review/merge into `main`.
