# Security policy

This policy tells you how to send a security problem to the D-Modem
maintainers in private. It applies to all repositories in the D-Modem
organization.

## Supported versions

We make security fixes on the `main` branch. The `nightly` release
gets the fixes in the next build. We do not make fixes for older builds.

## How to send a report

**Do not open a public issue for a security problem.** A public issue
shows the problem to all persons before a fix is available.

Use GitHub private vulnerability reporting:

1. Go to the **Security** tab of the repository that has the problem.
2. Click **Report a vulnerability**.
3. Complete the form and send it.

For the D-Modem repository, you can also go directly to
<https://github.com/D-Modem/D-Modem/security/advisories/new>.

Only you and the maintainers can see the report. If the
**Report a vulnerability** button is not available, open a public issue
that asks for a private channel. Do not put the details of the problem
in that issue.

## What to put in the report

Give as much of this data as possible:

- The repository, the version or commit, and the platform.
- A description of the problem and its effect.
- The steps that cause the problem. A proof of concept or a test case
  helps us.
- The configuration that you used (for example, the SIP settings or the
  AT commands).
- Your name or handle, if you want us to credit you.

## What occurs after you send a report

1. We read the report and send you a reply.
2. We examine the problem and tell you if we can make it occur again.
3. We make a fix in a private fork, if possible.
4. We release the fix and publish a GitHub security advisory. We credit
   you in the advisory, if you agree.

Do not publish the problem before we release the fix, unless we agree
on a date with you.
