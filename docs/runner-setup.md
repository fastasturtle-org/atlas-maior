# Set up the optional macOS runner

Read the [runner overview](runner.md) first. Use a local test account
and a trusted Git checkout. You need the [macOS build tools](../DEVELOPMENT.md#build-and-test)
and access to Keychain Access and System Settings. The runner has its own
permission grant. A normal scan requires none of these setup steps.

## Steps

### a. Make the signing certificate

1. Open Keychain Access with `open -a "Keychain Access"`.
2. Choose **Keychain Access → Certificate Assistant → Create a Certificate**.
3. Enter `dirtree local signing`. The [installer](../scripts/install-runner.sh)
   expects this exact local name.
4. Choose **Self Signed Root** as the identity type and **Code Signing** as the
   certificate type. Use the default certificate options and finish creation.

Keep the private key in your login keychain. This identity is for the local
development runner only.

### b. Check the certificate

```sh
security find-identity -p codesigning
```

Look for the exact signing name in the list of matching identities.
A self-signed certificate can be absent from the trusted-only list
produced with `-v`.

### c. Install the runner

Review the planned steps from the repository root. Run the second
command only when ready to install.

```sh
scripts/install-runner.sh --dry-run
scripts/install-runner.sh
```

The script builds in `build/install`, creates
`~/Applications/AtlasMaiorRunner.app`, signs the CLI and app, verifies
the signature, installs `~/Library/LaunchAgents/local.maior.runner.plist`
and loads it with `launchctl`. If Keychain Access requests permission,
verify the signing tool and certificate before granting access.

### d. Give Full Disk Access to the runner

1. Open **System Settings → Privacy & Security → Full Disk Access**.
2. Click **+** and authenticate if prompted.
3. Press **Cmd+Shift+G** and enter `~/Applications/AtlasMaiorRunner.app`.
   Choose **Open** and enable access for **AtlasMaiorRunner**.

### e. Check the access

```sh
build/install/src/maior runner probe
```

Check that the result reports Full Disk Access as present. The probe
reports access outcomes without printing the protected folder's contents.

## Use the runner

```sh
build/install/src/maior runner scan ~/Library --files 10
build/install/src/maior-bench ~/Library --runner
```

Keep any reports containing paths private. Reinstall the runner to use
new code. See [the command reference](runner.md#use) for other options.

## Keep the certificate

macOS identifies the runner by its bundle ID and signing certificate.
Keep the same certificate across rebuilds. Check permissions again if
the certificate or installation path changes.

## If the install fails

- If the identity is missing, verify the certificate's name and that the
  login keychain contains its private key.
- If signing fails, inspect the diagnostic and certificate in Keychain
  Access. Avoid changing system-wide trust settings to fix a local build.
- If the designated requirement contains a code hash, stop the installation
  and check which certificate signed the app before granting access.

## Undo everything

Use the [runner removal steps](runner.md#remove) to unload the LaunchAgent,
revoke access and remove its files. Remove a local test certificate only
if you are certain that nothing else needs it. Deleting its private key
can prevent signing future builds with the same identity.
