# Security policy

## Reporting a vulnerability

Report it privately through [GitHub's vulnerability form](https://github.com/shakfu/spore/security/advisories/new). Do not open a public issue.

Include:

- the spore version or commit, and the platform;

- the configuration: TCP or Unix socket, token, `origins`, `hosts`, and any proxy;

- a request or program that shows the problem.

## Supported versions

Fixes go into the latest release. Older releases get none.

## Scope

In scope:

- bypassing the Host, Origin, token or peer checks;

- reading files outside the `spore_serve_dir()` root, other than through a symlink in it;

- memory errors, or a request that stops the server from answering others.

Not covered by design: see "Not covered" in [README.md](README.md#security).
