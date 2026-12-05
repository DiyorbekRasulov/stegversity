# Security

This tool parses image files that other people made, so a crash or a memory bug in the parser is a security bug. So is any way to get data out of a keyed image without the password, or to make `steg decode` write somewhere other than where it should.

## Reporting a bug

Please report it privately through GitHub's private vulnerability reporting: the **Report a vulnerability** button on the repository's Security tab. Don't open a public issue for it.

A useful report has the version or commit, the command you ran, and the input file that triggers it. Crashes found by fuzzing are welcome as they are.

I will acknowledge a report within a week. Once a fix is ready, I will credit you in the release notes unless you'd rather not be named.

## What is not a vulnerability

These are documented limits, not bugs. [docs/THREAT_MODEL.md](docs/THREAT_MODEL.md) covers them:

- Detecting that an image holds data. LSB embedding is detectable, and [docs/DETECTION.md](docs/DETECTION.md) measures how well.
- Losing the payload after the image is edited or recompressed.
- A weak password being guessed.

## Supported versions

Only the latest release and `main` get fixes.
