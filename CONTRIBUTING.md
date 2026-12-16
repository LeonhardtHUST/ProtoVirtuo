# Contributing

Thanks for contributing to ProtoVirtuo.

## Contributor License Agreement

You must sign the [Contributor License Agreement](CLA.md) before we can merge
your pull request. On your first pull request, a bot will ask you to post this
comment to sign the agreement.

    I have read the CLA Document and I hereby sign the CLA

Your signature covers future contributions. You keep the copyright to your
work. The CLA allows us to maintain and relicense the project.

## What to contribute

Adding a part is a good place to start. Write a generator in `src/partlib.cpp`
that defines three small vector drawings and the pin positions. Register it in
both `generators()` and `partLibrary()`.

## Before you send a pull request

- Run `--selftest` and make sure it passes.
- Limit each pull request to one feature or fix.
- For third-party code or assets, include the source and license. We accept
  only permissive licenses (MIT, BSD, zlib, Apache-2.0, CC0 and OFL for fonts).

## Commit messages

Use Conventional Commits with a Chinese summary, for example
`fix(sim): 修正端口电流方向`. Include at least one Chinese character in the
summary, use at most 50 Unicode code points, and omit a final period or
semicolon. A leading identifier such as MCP is fine. Prefer an action verb.

With Node.js 22.12+ and pnpm, run `pnpm install` at the repository root to
install commitlint and the commit-msg hook. Run `pnpm run hooks:install` to
repeat setup or if install scripts were skipped. If you already manage hooks, call [.githooks/commit-msg](.githooks/commit-msg)
with the message file from your existing hook. These tools are optional for
building ProtoVirtuo. Check a message with `echo 'docs: 更新构建说明' | pnpm run commitlint`.
