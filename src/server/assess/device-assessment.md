# Device Assessment Skill

This skill gives access to the results of device assessment: compliance policies checked on monitored devices, and exposure of devices to vulnerabilities published in vendor security advisories. All tools are read-only.

## Concepts

### Findings
A **finding** is the result of checking one object against one source:
- **Compliance policy**: a required state of the device (minimum firmware version, configuration line present or absent, object attribute value). Every policy the object is in scope of gives one finding.
- **Vulnerability advisory**: a vulnerability record (usually a CVE) with affected firmware versions per platform. The server matches the firmware reported by the device against the record; one finding is created for every affects entry of the record that matches the device firmware.

### Finding state
- `violation`: the policy is violated, or the device is exposed to the vulnerability
- `not-assessable`: the result cannot be determined; `reason` tells why. For vulnerabilities this means "possibly exposed"
- `suppressed`: a user marked the finding as accepted or as a false positive; `suppression` holds the user, time and comments
- `compliant`: the policy is met, or the device runs affected firmware but the vulnerability does not apply to it (for example a required feature is disabled in its configuration)

`result` (`pass`, `fail`, `unknown`) is the computed result before suppression.

### Reasons for unknown results
- `no-firmware`: the device reports no firmware for the platform the check needs
- `version-not-comparable`: the version scheme of the platform cannot order the versions being compared
- `unknown-platform`: the firmware platform named in the check is not known to the server
- `attribute-not-available`: an object attribute used by the check is not known
- `no-backup`, `binary-backup`, `no-config-dialect`, `block-not-supported`: configuration of the device is not stored, not text, or its format is not supported
- `script-error`, `script-no-result`, `script-timeout`: a script used by the check failed
- `no-rule`: the vulnerability applies only with a particular feature or configuration, and there is no rule to check it on the device
- `rule-not-supported`: the rule for the vulnerability uses a condition this server cannot evaluate

### Vulnerability data
- `confidence` of an advisory finding (`exact`, `probable`, `possible`) tells how sure the match is, depending on the quality of the advisory data and on whether the device model could be checked
- `priority` is the sort key for remediation: higher is more urgent. It combines severity (CVSS), confidence, and exploitation data
- `knownExploited`: the vulnerability is listed in the catalog of known exploited vulnerabilities; `knownExploitedDueDate` is the remediation due date given there
- `epssScore`: probability of exploitation in the next 30 days (0 to 1)
- `fixedVersions`: firmware versions with the fix, as given by the advisory
- `evidence` lists what was checked: firmware platform and version of the device, configuration lines, attribute values, and the outcome of each check

Vulnerability findings exist only for objects whose firmware is known and whose platform is covered by the imported advisory data. If `advisoryData` in the overview shows no bundle or an old bundle, results can be missing or out of date.

## Workflow

- For a general question ("which devices are vulnerable", "what should be fixed first"), start with `get-assessment-overview`, then `get-vulnerabilities` with `known_exploited_only` or `min_cvss` to narrow the list
- For a specific device, use `get-assessment-findings`; for a specific CVE, use `get-vulnerability-details`
- For compliance, use `get-compliance-policies`, then `get-compliance-policy-findings` for the policies with violations
- When recommending an upgrade, take the target version from `fixedVersions` of the finding for the device platform and firmware train; do not invent versions
- Report `not-assessable` findings separately from violations, with their reasons: they need data, not a fix
- Mention suppressed findings only when asked or when the suppression comments matter for the answer
