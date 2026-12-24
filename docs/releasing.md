# Making a release

For maintainers. Versions follow semver; Python writes pre-releases shorter:

| Tag | `version` in `pyproject.toml` |
|---|---|
| `v0.1.0-alpha.1` | `0.1.0a1` |
| `v0.1.0-beta.1` | `0.1.0b1` |
| `v0.1.0-rc.1` | `0.1.0rc1` |
| `v0.1.0` | `0.1.0` |

1. CI on `main` is green.
2. Set `version` in `pyproject.toml` in a pull request, and merge it.
3. Tag that commit and push the tag.
4. The workflow "Release" checks that the tag and the version agree, builds and
   tests the wheels, and makes a **draft** release with the wheels and the test
   programs for beta testers. Nobody else sees a draft.
5. Look at the draft, write the notes, and publish it.
6. For PyPI, start the workflow "Publish to PyPI" by hand with the tag. It
   uploads the wheels of the published release. PyPI never lets a version be
   replaced: a mistake needs a new version.

PyPI has to know the workflow first: in the PyPI account, under "Publishing", a
trusted publisher for the project `miyov-ui` with this repository, the workflow
`pypi.yml` and the environment `pypi`. It needs no password or token.

Not automatic, on purpose: the pull request to the vcpkg registry, only for
finished versions, and the documentation site.

From `v0.1.0` on, the interface in `include/miyov/` only grows. Before that tag,
`mv_render_prewarm`, `mv_font_register_file` and `mv_font_register_memory` are
frozen with the rest, and `tests/abi_layout.inc` is the baseline that `test_abi`
compares with.
