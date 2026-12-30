# Check a Mac scan with online-only iCloud files

On a Mac, use an account that already has iCloud Drive. This
procedure uploads two generated files. Do not select personal data, an
existing project, the home folder or the entire drive. Use the ordinary
CLI and desktop app. There is no need to change sync settings, give Full
Disk Access, enable a runner or turn on deletion.

## Prepare a disposable folder

1. In Terminal, create two synthetic files in a new local directory.

   ```sh
   sample="$(mktemp -d /tmp/maior-cloud.XXXXXXXX)" &&
     mkdir "$sample/nested" &&
     dd if=/dev/urandom of="$sample/first.bin" bs=1048576 count=8 &&
     dd if=/dev/urandom of="$sample/nested/second.bin" bs=1048576 count=8 &&
     printf '%s\n' "$sample"
   ```

2. Use Finder's **Go to Folder** with the printed path. Copy only this
   newly created directory to iCloud Drive. Wait for both uploads to
   finish. Show the **iCloud Status** column in Finder's list view.
   [Apple explains the status icons](https://support.apple.com/en-lamr/guide/mac-help/mchlc994344b/mac).
3. For each of the two test files, Control-click and choose **Remove
   Download**. This keeps the copy in iCloud.
   [Apple's iCloud Drive instructions](https://support.apple.com/en-gb/guide/mac-help/-mchl1a02d711/mac)
   describe this action. Stop if it is unavailable or the status of
   either file does not become **In iCloud**.
4. Keep both files visible in list view with the preview pane closed.
   Leave the Mac online. For 60 seconds watch for activity without
   scanning. If either file starts downloading, the baseline is unstable.
   Stop and repeat later. Avoid Quick Look, thumbnails and opening files.

## Exercise only the cloud copy

1. Type `maior scan --files 10 -- ` in Terminal, drag the new **folder**
   from iCloud Drive after the space and press Return. Verify that the
   root is the new cloud folder and the scan read its two entries.
2. Launch Atlas Maior normally, select that same folder in its picker
   and wait for the map and rules to finish. Press **Rescan**, then
   close and reopen the same folder to cover both previews.
3. Watch the two Finder statuses throughout each step and for 60 seconds
   afterward. Both must remain **In iCloud**. A transfer indicator or a
   change to downloaded is a failure, even if the file is later evicted.
   A permission denial, missing placeholder or skipped scan is inconclusive.
4. Record the app version, macOS version, outcome for each step, the
   observed statuses and any transfer activity. Leave out personal paths,
   account details, screenshots of other files and private URLs. Clean up
   only the disposable copies when finished.

This checks visible behavior for one provider and OS version. The
[macOS thread policy](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_resource.c#L2380)
also has an automated test. A passing policy test alone cannot establish
the provider's behavior.

## Check the cost on a local disk

For a timing comparison, use a separate local temporary directory and
two optimized builds. On an idle, awake Mac connected to power,
create one fixture with `maior-maketree <new-local-path> --preset random
--seed 3 --files 20000`. Alternate five warm runs of each CLI with
`maior scan --files 10 --json -- <new-local-path>`. Report median
`elapsed_ms` and compare the file counts. Exclude cloud copies from the
timing. Keep reports containing local paths out of source control.
