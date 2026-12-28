# Security policy

## Reporting a vulnerability

Please do not open a public issue for a vulnerability.

Use GitHub's private vulnerability reporting: on the
[Security tab](https://github.com/ambroise-leclerc/cppmcache/security) of the repository, choose
"Report a vulnerability". Only the maintainers can read the report. Say which version and which
platform you ran, what you did, and what you expected; a command line or a small project that
shows it helps most.

You will get an answer within a week. A fix is prepared in private, released, and then described in
the release notes, with credit to you if you wish it.

## Supported versions

Fixes are made on the latest release only, and on the candidate for 1.0.0 while it is out: upgrade to one
of them before you report, or say why you cannot. The action in this
repository installs the release it is pinned to: update the pin.

## What counts

cppmcache reads data it did not write: from a remote cache (HTTP/1.1, HTTP/2, HPACK, gRPC,
protobuf), from the cache directory, and from the compiler. Of interest are:

- a crash, a hang or an out-of-bounds read or write caused by data from a server or from the
  cache directory;
- an object that is served for a compilation whose result it is not, with the digests intact;
- a secret (a token, a password) that is logged, printed or sent where it should not be;
- a way around the verification of a server's certificate.

What the cache does and does not protect from is written in
[docs/usage.md](docs/usage.md#who-is-trusted). Everything that follows from "whoever can write to the
cache is trusted" is a property of the design that is documented there, not a vulnerability; a way
to get such write access without being allowed it is.
