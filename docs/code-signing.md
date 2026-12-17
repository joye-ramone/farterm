# Free code signing through SignPath Foundation

How to get `farterm.exe` signed at no cost, so a downloaded release does not
come from an "unknown publisher". Written so that the same steps serve another
project of the same kind (Fire: MIT, public on GitHub, built and released by a
GitHub workflow from `v*` tags).

Status: **not applied for yet.** Nothing in the build signs anything today.

The facts below were read from SignPath's own pages on 2026-12-17; the links
are at the end. Where a page did not say something, this file says so instead
of guessing.

## What you get, and what you do not

- SignPath Foundation signs open-source projects for free: "For OSS projects,
  our services are free of charge."
- The certificate is the Foundation's, not yours. Windows shows **SignPath
  Foundation** as the publisher of the signed file.
- Acceptance is at their discretion ("We're under no obligation to accept your
  project"), and they may pause the subscription or revoke the certificate.
- Every release needs a manual approval of its signing request. A release is
  no longer fully hands-off: someone on the team approves it in SignPath.
- SignPath's pages say nothing about SmartScreen. My understanding, not
  theirs: a signature removes "unknown publisher", while the SmartScreen
  download warning depends on reputation and may still appear for a while.

## Conditions

| Condition | farterm | Fire |
| --- | --- | --- |
| OSI-approved licence, no commercial dual licensing | MIT | MIT |
| No proprietary components (system libraries excepted) | libvterm is MIT; nothing else bundled | to check |
| Public source, actively maintained, already released | yes, v0.1.0 | yes, v0.7.0 |
| Functionality described where it is downloaded | README | README |
| Built from source in a verifiable way, on GitHub-hosted runners | yes (`windows-latest`) | yes |
| Product name and product version set in the file | yes (`src/farterm.rc`) | **no version information in `fire.rc` yet** |
| Multi-factor sign-in for GitHub and SignPath, every team member | to do | to do |
| "Code signing policy" published (see below) | to do | to do |
| Only your own project and your own binaries are signed | yes | yes |

Not allowed at all: hacking or security-scanning tools, anything that works
against the user's privacy, system changes that are not disclosed, installers
without an uninstaller. For farterm the last point matters once it can add
itself to Explorer's menu: it must be able to remove itself again.

## Before applying: what to publish

SignPath wants a section titled **Code signing policy** on the project's home
page, and the attribution on the home and download pages. For a one-person
project the three roles are the same person. A section like this in the README
covers it:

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
keep them as they are. The same attribution belongs in the notes of each signed
release.

## Applying

1. Turn on two-factor sign-in for the GitHub account.
2. Add the section above to the README and push it.
3. Fill in the form at <https://signpath.org/apply>. What the form asks and how
   long an answer takes is not stated on their pages.

One application covers one project; Fire needs its own.

## After approval: SignPath side

1. In the SignPath organization you are given, add the predefined trusted
   build system **GitHub.com** and link it to the project.
2. Create an artifact configuration that says what inside the uploaded zip is
   signed. The workflow uploads the package folder as one GitHub artifact,
   which is a zip, so the root is `<zip-file>`:

   ```xml
   <zip-file>
     <pe-file path="farterm.exe">
       <authenticode-sign/>
     </pe-file>
     <pe-file path="FarTermQView/FarTermQView.dll">
       <authenticode-sign/>
     </pe-file>
   </zip-file>
   ```

   The flat form is from SignPath's syntax page; the path into a subfolder is
   my assumption and has to be checked there.
3. Create an API token for a user that may submit signing requests and store it
   in the GitHub repository as the secret `SIGNPATH_API_TOKEN`.
4. Note the organization id, the project slug and the signing policy slug; the
   workflow needs them.

## After approval: the workflow

SignPath checks that the file it signs was built by a GitHub workflow on
GitHub-hosted runners and was stored as a workflow artifact first. So the order
in `.github/workflows/build.yml` becomes: build, package, **upload the unsigned
artifact, ask for the signature, wait, download the signed files**, and only
then publish the release from the signed files.

```yaml
      - name: Upload Windows x64 artifact
        id: upload-unsigned
        uses: actions/upload-artifact@v4
        with:
          name: farterm-windows-x64
          path: farterm-windows-x64/

      - name: Sign (release tags only)
        if: startsWith(github.ref, 'refs/tags/v')
        uses: signpath/github-action-submit-signing-request@v3
        with:
          api-token: '${{ secrets.SIGNPATH_API_TOKEN }}'
          organization-id: '<SignPath organization id>'
          project-slug: 'farterm'
          signing-policy-slug: '<signing policy slug>'
          github-artifact-id: '${{ steps.upload-unsigned.outputs.artifact-id }}'
          wait-for-completion: true
          wait-for-completion-timeout-in-seconds: 3600
          output-artifact-directory: 'signed'
```

Then the release step zips and attaches what is in `signed/` instead of the
unsigned folder.

Notes:

- Signing only on tags keeps ordinary pushes from queueing requests that each
  need an approval.
- The action waits 600 seconds by default. An approval by hand can take longer,
  hence the longer timeout; the job fails if nobody approves in time, and the
  tag's run can then be started again.
- `actions/upload-artifact` must be v4 or newer. SignPath's example uses v7.
- The organization id and the slugs are not secrets; the API token is.

## What changes for a release

1. Push the tag, as now.
2. The run stops at "Sign" until the request is approved in SignPath.
3. Approve it; the run downloads the signed files and publishes the release.
4. The release notes carry the attribution line.

## For Fire

The same steps, with these differences:

- Add version information (product name, product version) to `fire.rc` first;
  farterm's `src/farterm.rc` and the "Version" block in its `CMakeLists.txt`
  can be copied.
- Fire's workflow uploads the zip and the loose files together; upload one
  folder as the artifact, as farterm does, so the artifact configuration is
  simple.
- Its own application, project slug and artifact configuration.

## Sources

- <https://signpath.org/> - who it is for
- <https://signpath.org/terms> - the conditions and the required wording
- <https://signpath.org/apply> - the application form
- <https://docs.signpath.io/trusted-build-systems/github> - the GitHub integration and the action's inputs
- <https://docs.signpath.io/artifact-configuration/syntax> - artifact configuration
- <https://github.com/SignPath/github-action-submit-signing-request> - the action
