# Contributing to LordBridge

Thanks for helping. LordBridge follows the same rules as LordOS, because it runs on top of it.

## Before you write code

- Read [docs/SECURITY.md](docs/SECURITY.md) and [docs/PHASES.md](docs/PHASES.md). Anything that needs something new
  from LordOS (a root action, a native call, a helper, a library, a network path) is a **hook**: open an issue first
  and wait for the LordOS maintainer's approval. Pull requests that add one without approval are closed.
- Never add Google's apps, ARM translation libraries, or any file whose licence does not allow us to redistribute it,
  to this repository, its releases or its test data.
- English only in code, comments, commit messages and documents.

## Code

- C11, built with `-Wall -Wextra -Wpedantic -Wshadow -Wformat=2`, and no warnings.
- `make test` runs the unit tests under AddressSanitizer and UBSan; every parser gets tests and, when it reads data
  from outside (APK, PE, catalogs, binder replies), a fuzz target.
- Small, readable modules. Paths built from names go through `lb_name_ok` first.

## Testing by hand

Tests pass on code that is wrong on real machines. Every pull request says what a person saw: what you tried, on what
(machine or virtual machine, graphics card, LordOS version) and what happened. Prototypes run on test virtual
machines, never on someone's daily computer.

## Developer Certificate of Origin

Every commit must be signed off:

```sh
git commit -s
```

This adds a `Signed-off-by: Your Name <you@example.com>` line, which states that you agree to the
[Developer Certificate of Origin 1.1](https://developercertificate.org/):

> By making a contribution to this project, I certify that:
>
> (a) The contribution was created in whole or in part by me and I have the right to submit it under the open source
> license indicated in the file; or
>
> (b) The contribution is based upon previous work that, to the best of my knowledge, is covered under an appropriate
> open source license and I have the right under that license to submit that work with modifications, whether created
> in whole or in part by me, under the same open source license (unless I am permitted to submit under a different
> license), as indicated in the file; or
>
> (c) The contribution was provided directly to me by some other person who certified (a), (b) or (c) and I have not
> modified it.
>
> (d) I understand and agree that this project and the contribution are public and that a record of the contribution
> (including all personal information I submit with it, including my sign-off) is maintained indefinitely and may be
> redistributed consistent with this project or the open source license(s) involved.

Contributions are accepted under the MIT licence in [LICENSE](LICENSE).
