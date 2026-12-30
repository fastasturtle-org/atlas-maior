# Reporting a security problem

**Keep security details private.** Do not open a public issue or pull
request about a possible vulnerability. Do not post a reproduction in a
discussion, forum or public log.

## Private reporting

Use [GitHub private vulnerability reporting](https://github.com/fastasturtle-org/atlas-maior/security/advisories/new).
You can also open this project's **Security** tab on GitHub.
Under **Advisories**, select **Report a vulnerability**. Confirm that you
are submitting a private report to the project maintainers. See
[GitHub's private reporting instructions](https://docs.github.com/en/code-security/how-tos/report-and-fix-vulnerabilities/report-privately).

If the private form is missing, **withhold the details** until the route
is verified. The Debian maintainer address cannot receive reports.
Never use the public bug template as a fallback.

## What to include privately

- The affected version, operating system, CPU architecture and installation method.
- What access was expected, what happened instead and who could be affected.
- Minimal steps using invented names and disposable test files. Describe
  any unexpected removal without repeating it on real data.
- Whether the behaviour involves a local window, browser session, agent
  or SSH host. Use a fictional alias.

Examples of security issues include unexpected removal, access outside
the chosen folder, exposed credentials or access to another user's
session. Even in a private report, omit actual tokens, private keys,
startup URLs, personal paths, real host names, full logs, snapshots
and memory dumps.

## If you suspect exposure

Stop the affected server, close its windows and disconnect SSH sessions.
A leaked reusable credential needs replacement before you restart.
Preserve any relevant evidence privately. If files were affected,
avoid further writes to the affected location.

[Permissions and stored data](docs/permissions.md) · [First map](README.md)
