# Device Assessment Setup

The assessment module (`assess`) compares firmware versions of network devices
with published vulnerability data, and checks devices against compliance
policies. Vulnerability data is imported as a signed bundle, which is built from
public sources with the command line tool `nxbundle`.

Commands below use `~/assess` as working directory and `example` as publisher
name. Run server console commands with `nxadm` as shown, or enter them in the
server console view of the management client.

## 1. Enable the module

Add the module to `netxmsd.conf` and restart the server:

```
Module = assess
```

Check that `ASSESS` is in the list of loaded modules:

```bash
nxadm -u admin -P -c "show modules"
```

Import of bundles, the trust store and policies require the system access right
"Manage compliance policies".

## 2. Download vulnerability data

`nxbundle` reads files and never connects to the network, so the data can be
downloaded on another machine.

```bash
mkdir -p ~/assess/nvd && cd ~/assess

# CVE records (about 1.3 GB for three years)
git clone --depth 1 --filter=blob:none --sparse https://github.com/CVEProject/cvelistV5.git
git -C cvelistV5 sparse-checkout set cves/2021 cves/2022 cves/2023 cves/2024 cves/2025 cves/2026

# NVD records for MikroTik RouterOS
curl -o nvd/routeros.json "https://services.nvd.nist.gov/rest/json/cves/2.0?virtualMatchString=cpe:2.3:o:mikrotik:routeros"

# CISA catalog of known exploited vulnerabilities, FIRST exploit prediction scores
curl -o kev.json https://www.cisa.gov/sites/default/files/feeds/known_exploited_vulnerabilities.json
curl -L -o epss.csv.gz https://epss.empiricalsecurity.com/epss_scores-current.csv.gz
```

Select the years that cover the firmware in use: old firmware needs older CVE
records. NVD records are useful for vendors that do not publish CVE records with
usable version data themselves, such as MikroTik. CSAF 2.0 documents of vendors
can be added with the option `--csaf`.

## 3. Create a signing key and trust it

The server accepts only bundles signed with a key from its trust store.

```bash
nxbundle keygen key.pem
nxbundle pubkey key.pem
nxadm -u admin -P -c "assess key add example <public key>"
```

The key is created once. Keep `key.pem` private: whoever has it can create
bundles that the server accepts. The publisher name consists of lowercase
letters, digits and hyphens, and has to be the same in the trust store and in the
bundle. Keys can also be added in the management client: Configuration, "Bundle
signing keys".

## 4. Build and import the bundle

```bash
nxbundle build -k key.pem -p example --cve cvelistV5/cves --nvd nvd --kev kev.json --epss epss.csv.gz full.nxab
nxadm -u admin -P -c "assess import $HOME/assess/full.nxab"
```

The file is read by the server process, so give an absolute path on the server
that the server can read. In the management client the bundle is uploaded from
the local machine: Configuration, "Assessment bundles".

From another machine, for example in a scheduled job, the bundle can be uploaded
over the web API (request body up to 10 MB), with the token of a user that has the
right "manage compliance policies":

```bash
curl -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/octet-stream" \
   --data-binary @full.nxab http://<server>:8000/v1/assessment-bundles
```

Response code 201 means the bundle was imported, 409 that it was rejected (the
reason and the import report are in the response) and 400 that the file is not a
bundle signed with a trusted key. Keys, advisory rules and compliance policies can
be managed over the web API as well; see `openapi.yaml`.

The tool lists source records that it could not convert. This is normal, the rest
of the data is used. Run `nxbundle build` without arguments for all options.

Nodes with firmware on the platforms concerned are evaluated automatically after
the import.

## 5. View the results

In the management client:

- tab "Vulnerabilities" of a node
- view "Vulnerabilities" in the Tools perspective, for all nodes

In the server console:

| Command | Purpose |
|---------|---------|
| `assess run <node ID>` | Evaluate one node now |
| `assess findings <node ID>` | Show findings of a node |
| `assess sweep` | Evaluate all nodes |
| `assess bundles` | Show import history |

The AI assistant and MCP clients get the results through the skill `device-assessment`
(read-only): overview of all objects, findings of an object, vulnerabilities with exposed
objects, details of a vulnerability, compliance policies and their findings.

## 6. Compliance policies

Create a policy in Configuration, "Compliance policies", and assign it to nodes. A
policy without an assignment checks nothing.

- Checks of firmware version and object attributes work without further setup.
- Checks of lines in the device configuration need a stored backup of the device
  configuration. Without it the result is "not assessable".

Compliance policies do not need a bundle.

## 7. Update the data

Run `git -C cvelistV5 pull`, download the other files again, and repeat step 4.
The server refuses a bundle that is not newer than the last one of the same type
and publisher; the sequence number of a bundle is its creation time by default, so a newly built
bundle is always accepted.

The KEV catalog and EPSS scores change daily. To update only them, build a smaller
bundle with the option `-t enrichment` and the same sources, and import it the same
way.

## Supported platforms

The node needs firmware information with a known platform, which is collected by
the network device driver during configuration poll.

| Platform | Vulnerabilities from `nxbundle build` | Configuration checks |
|----------|:---:|:---:|
| Juniper Junos OS, Junos OS Evolved | yes | yes |
| MikroTik RouterOS | yes | yes |
| MikroTik RouterBOOT | yes | no |
| HPE Aruba AOS-CX, ArubaOS-Switch | yes | yes |
| HPE iLO 4, 5, 6, 7 | yes | no |
| Cisco IOS, IOS XE, NX-OS | yes, except NVD data | yes |
| Cisco ASA | no | no |
| Hirschmann Classic | no | no |
| Waystream iBOS | no | no |
| EtherNet/IP devices | no | no |

A device that reports its firmware version without a known platform is not checked
for vulnerabilities.

## Troubleshooting

| Symptom | Check |
|---------|-------|
| Bundle is not accepted | `assess verify <file>` shows the reason; `assess keys` lists trusted keys |
| Node has no findings | Firmware platform of the node (NXSL attribute `firmwarePlatform`); run a configuration poll if it is empty |
| Policy is not evaluated for a node | `assess scope <policy ID>` lists nodes in scope of the policy |
