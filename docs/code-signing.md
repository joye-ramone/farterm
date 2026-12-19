# Free code signing through SignPath Foundation

How to get `farterm.exe` signed at no cost, so a downloaded release does not
come from an "unknown publisher". Written so that the same steps serve another
project of the same kind (Fire: MIT, public on GitHub, built and released by a
GitHub workflow from `v*` tags).

Status: **prepared, not applied for.** The repository side is ready (see "What
is already in place"); nothing is signed until SignPath accepts the project and
three settings are filled in.

The facts below were read from SignPath's own pages on 2026-12-17; the links
are at the end. Where a page did not say something, this file says so instead
of guessing.

## What you get, and what you do not

- SignPath Foundation signs open-source projects for free: "For OSS projects,
  our services are free of charge."
- The certificate is the Foundation's, not yours. Windows shows **SignPath
  Foundation** as the publisher of the signed file.
- Acceptance is at their discretion ("We're under no obligation to accept your
  project, and there is no independent arbitration mechanism"), and they may
  pause the subscription or revoke the certificate.
- "Every release needs manual approval for signing." A release is no longer
  fully hands-off: you approve its signing request in SignPath.
- SignPath's pages say nothing about SmartScreen. My understanding, not
  theirs: a signature removes "unknown publisher", while the SmartScreen
  download warning depends on reputation and may still appear for a while.

## The hurdle: reputation

The terms say: "For executable programs that may be downloaded and executed
based on our signature, we require a certain verifiable reputation." The
application form has a required field for it:

> Reputation: Provide links or information showing that your project is widely
> used or trusted. Examples: media coverage, blog posts, download statistics,
> GitHub insights, or community discussions.

On 2026-12-17 farterm's repository was hours old with no stars, and Fire's was
a day old with one star and 19 release downloads. An application now has
little to put in that field and may well be declined. The terms ask applicants
not to argue a decision, so it is better to apply once there is something to
show: stars, download counts, a forum thread, a mention somewhere.

## Conditions

| Condition | farterm | Fire |
| --- | --- | --- |
| OSI-approved licence, no commercial dual licensing | MIT | MIT |
| No proprietary components (system libraries excepted) | libvterm is MIT; nothing else bundled | to check |
| Actively maintained, already released in the form to be signed | yes, v0.1.0 | yes, v0.7.0 |
| Functionality described on the download page | README | README |
| Built from source in a verifiable way, on GitHub-hosted runners | yes (`windows-latest`) | yes |
| Product name and one product version in every signed file | yes, exe and plugin DLL | **no version information in `fire.rc` yet** |
| Verifiable reputation | **not yet** | **not yet** |
| Multi-factor sign-in for GitHub and SignPath, every team member | to do | to do |
| "Code signing policy" on the home and download pages | text ready below; add when applying | to do |
| Only your own project and your own binaries are signed | yes | yes |

Also required: no malware, no hacking or security-scanning tools, nothing that
works against the user's privacy, no change to the system without a warning,
and an uninstall for anything that installs. For farterm the last two matter
once it can add itself to Explorer's menu: it must say so and be able to
remove itself again.

Upstream binaries (a DLL of another open-source project) may be included in a
signed package but not signed with this certificate. farterm bundles none:
libvterm is compiled in from source.

## The code signing policy

SignPath wants the term "Code signing policy" on the project's home page and
on its download page, with the attribution, the roles and a privacy statement.
For a one-person project the three roles are the same person. This section
goes into the README **when the application is sent**, not before: until then
it would claim something that is not true.

```markdown
## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io),
certificate by [SignPath Foundation](https://signpath.org).

- Committers and reviewers: [joye-ramone](https://github.com/joye-ramone)
- Approvers: [joye-ramone](https://github.com/joye-ramone)

Privacy: this program will not transfer any information to other networked
systems unless specifically requested by the user or the person installing or
operating it.
```

The attribution line and the privacy sentence are SignPath's required wording;
keep them as they are. The check for updates keeps to the sentence: it is made
only after a yes to farterm's question or from the menu. The workflow adds the
attribution, with a link to this section, to the notes of each signed release,
which is the download page.

## The application form

At <https://signpath.org/apply>. Fields marked * are required.

| Field | For farterm |
| --- | --- |
| Project Name * | `farterm` ("a Google search for this name should clearly identify your project") |
| Repository URL * | `https://github.com/joye-ramone/farterm` |
| Homepage URL * | the same; a repository page is accepted |
| Download URL | `https://github.com/joye-ramone/farterm/releases` (must mention SignPath Foundation: the release notes do, once signed; the README section does from the start) |
| Privacy Policy URL | empty; needed only if the program collects user data |
| Wikipedia URL | empty |
| Tagline * | `A small native Windows terminal built to run Far Manager.` |
| Category * | a list to pick from |
| Description * | `farterm is a native Windows terminal (Direct2D, ConPTY) made for Far Manager 3: every Far key works, box characters are drawn as lines, and a small Far plugin shows pictures in the Quick View panel. It also runs cmd, PowerShell and other console programs, with tabs, history and search.` |
| Reputation * | links that show use: stars, release download counts, discussions (see "The hurdle") |
| Maintainer Type | a list to pick from |
| Build System * | a list to pick from; GitHub Actions |
| First Name *, Last Name *, Email * | yours; a SignPath user account is created with them |
| Company Name | empty |
| Primary Discovery Channel * | a list to pick from |
| Two checkboxes * | agreement to the Code of Conduct, and to storing your data |

The form ends with a reCAPTCHA. How long an answer takes is not stated.

One application covers one project; Fire needs its own.

## What is already in place

- **Version data.** `farterm.exe`, `fbox.exe` and the Far plugin `farterm.dll` all carry product
  name `farterm` and the same product version, taken from the git tag
  (`src/farterm.rc`, `far/plugin/farterm_plugin.rc`). SignPath requires this and
  checks it.
- **The workflow.** `.github/workflows/build.yml` has the steps "Sign the
  release files" and "Package the signed files". They run only for a `v*` tag
  and only if the repository variable `SIGNPATH_ORGANIZATION_ID` is set, so
  today they are skipped. When they run, the release is made from the signed
  files and its notes get the attribution line.
- **Not tested.** The signing steps cannot run before SignPath accepts the
  project. The first signed release is their first run; expect to adjust.

## After approval: SignPath side

1. In the SignPath organization you are given, add the predefined trusted
   build system **GitHub.com** and link it to the project.
2. Create the project (slug `farterm`) with this artifact configuration. The
   workflow uploads the package folder as one GitHub artifact, which is a zip,
   so the root is `<zip-file>`; the restrictions make SignPath refuse a file
   whose product name or version is not what the build said.

   ```xml
   <artifact-configuration xmlns="http://signpath.io/artifact-configuration/v1">
     <parameters>
       <parameter name="version" required="true" />
     </parameters>
     <zip-file>
       <pe-file path="farterm.exe" product-name="farterm" product-version="${version}">
         <authenticode-sign/>
       </pe-file>
       <pe-file path="fbox.exe" product-name="farterm" product-version="${version}">
         <authenticode-sign/>
       </pe-file>
       <pe-file path="farterm/farterm.dll" product-name="farterm" product-version="${version}">
         <authenticode-sign/>
       </pe-file>
     </zip-file>
   </artifact-configuration>
   ```

   The workflow passes `version` as the product version string it reads from
   the built `farterm.exe` (`0.1.1` for the tag `v0.1.1`). Whether SignPath
   compares that string or the four-number form is not stated; the first
   signing request will tell.
3. Create an API token for a user that may submit signing requests.

## After approval: GitHub side

In the repository's Settings, under "Secrets and variables", "Actions":

| Kind | Name | Value |
| --- | --- | --- |
| Secret | `SIGNPATH_API_TOKEN` | the API token |
| Variable | `SIGNPATH_ORGANIZATION_ID` | the organization id from SignPath |
| Variable | `SIGNPATH_PROJECT_SLUG` | `farterm` |
| Variable | `SIGNPATH_SIGNING_POLICY_SLUG` | the signing policy's slug, as SignPath names it |

Setting `SIGNPATH_ORGANIZATION_ID` is what switches signing on.

## What changes for a release

1. Push the tag, as now.
2. The run stops at "Sign the release files" until the request is approved in
   SignPath. It waits up to an hour, then fails; a failed run can be started
   again from GitHub.
3. Approve it; the run checks both signatures, builds the zip from the signed
   files and publishes the release.

## For Fire

The same steps, with these differences:

- Add version information (product name, product version) to `fire.rc` first;
  farterm's `src/farterm.rc` and the "Version" block in its `CMakeLists.txt`
  can be copied.
- Fire's workflow uploads the zip and the loose files together; upload one
  folder as the artifact, as farterm does, so the artifact configuration is
  simple. Then copy the two signing steps.
- Its own application, project slug and artifact configuration.

## Sources

- <https://signpath.org/> - who it is for
- <https://signpath.org/terms> - the conditions and the required wording
- <https://signpath.org/apply> - the application form
- <https://docs.signpath.io/trusted-build-systems/github> - the GitHub integration and the action's inputs
- <https://docs.signpath.io/artifact-configuration/syntax> - artifact configuration, parameters
- <https://docs.signpath.io/artifact-configuration/reference> - file metadata restrictions
- <https://github.com/SignPath/github-action-submit-signing-request> - the action
