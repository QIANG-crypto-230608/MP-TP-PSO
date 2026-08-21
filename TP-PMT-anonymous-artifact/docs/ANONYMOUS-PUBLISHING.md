# Anonymous Publishing Checklist

The release tree contains no intended author or institution identifier, but
Git and GitHub can disclose identity independently of file contents.

1. Run `./scripts/audit-anonymity.sh` before the first commit and before every
   submission update.
2. Create a new repository without copying any existing `.git` directory.
3. Set repository-local anonymous commit metadata:

   ```bash
   git init -b main
   git config --local user.name "Anonymous Authors"
   git config --local user.email "anonymous@example.invalid"
   git add .
   git commit -m "Anonymous artifact release"
   ```

4. Verify author and committer fields with:

   ```bash
   git show --no-patch --format=fuller HEAD
   git ls-files | sort
   ```

5. Do not use a personal account, laboratory organization, identifiable SSH
   key, signed commit, personal email, or repository name associated with the
   authors. Prefer the conference artifact service when available.
6. Do not upload raw experiment logs, shell history, absolute server paths,
   certificates, core dumps, build caches, or the distribution archive itself
   into the Git repository.
7. Inspect the repository in a private browser window. Confirm that its owner,
   URL, profile, commit signature, actions, issues, and linked accounts do not
   reveal identity.

Public third-party project names and their authors remain in the artifact as
required attribution. Replace `Anonymous Authors` only after deanonymization.
