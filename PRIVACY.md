# Privacy Statement — openswmm.gui

**Version 1.3 — last updated December 27, 2026**

This statement explains what personal information the openswmm.gui software handles, and what personal information the project keeps about the people who contribute to it. In short:

- **The software collects no personal information for us.** It has no accounts, telemetry, analytics, crash reporting, or advertising. It runs on your own machine. The only network connections are ones you set up or agree to yourself, described in Section 3. One of them, the plugin catalogue, contacts an address the project publishes; it is off until you turn it on, and it sends nothing about you. Installing a plugin from it downloads the plugin's files from its author's release page on GitHub, and only when you ask for that plugin.
- **AI features are off until you set them up.** If you add an AI provider with your own key and let an extension use it, that extension can send parts of your model to that provider. Nothing goes to the project. Section 3 says what is sent, to whom, and how to stop it.
- **We keep a small amount of information about contributors**, mainly GitHub identities and contributor-agreement records. Most of it is public by nature, because it lives in a public Git repository.
- **We never sell personal information or share it for advertising.**

---

## 1. Who is responsible

This project is maintained under the HydroCouple GitHub organization (<https://github.com/HydroCouple>). It is to be stewarded by the **HydroCouple Foundation**, a nonprofit that **has not yet been formed**. Until the Foundation is incorporated, the person responsible for personal information handled by the project is **Caleb Buahin** (GitHub: [@cbuahin](https://github.com/cbuahin)), its founding Executive Director. Where data protection law uses the term, he is the *controller*. When the Foundation is incorporated, that responsibility will pass to it and we will update this statement.

The project does not process personal information on behalf of anyone else. In particular, it does not receive, host, or run your models or data.

**Contact:** [support@hydrocouple.org](mailto:support@hydrocouple.org) for any privacy question or request.

This statement covers the software in this repository and the project's own handling of contributor information. It does not cover:

- **GitHub's own processing.** GitHub hosts the code and the contribution tools; see the [GitHub General Privacy Statement](https://docs.github.com/site-policy/privacy-policies/github-general-privacy-statement).
- **Third-party services you choose to connect the software to**, which are described in Section 3.
- **Software built by others** on top of this project.

---

## 2. What the software collects

Nothing, for us. Using the software sends no information to the project, and the project receives no information about who uses it or how. Anything the software stores stays on your device, and anything it transmits goes only to services you choose. The details for this package follow.

---

## 3. This package: openswmm.gui

openswmm.gui (SWMMVis) is a desktop application for building, running, and viewing OpenSWMM models. It has no accounts, telemetry, analytics, or crash reporting. It makes no connection to a project address unless you turn on the plugin catalogue, described below. **It makes no network connection when it starts or opens a model, unless you have agreed to online terrain or the project contains an online map.** It connects only for the actions below.

**Online maps you choose to add.**

- The *Add Basemap* dialog offers ready-made map sources (OpenStreetMap, CARTO, Stadia Maps, and Esri World Imagery) and accepts any XYZ, WMS, WMTS, WCS, WFS, or ArcGIS REST address you enter.
- The connection dialogs show an example address (a public WMS server and the OpenStreetMap WMTS service), but nothing is requested until you click *Test* or *Connect*.
- Once you add a map layer, or reopen a project that contains one, the application requests map images from that provider.
- **What the provider receives**, directly from your computer:
  - your IP address;
  - the area of the map you are viewing (tile coordinates or bounding box);
  - an identifier naming this application;
  - any user name, password, or custom HTTP headers you configured for that connection.
- Each provider's own privacy policy applies, for example the [OpenStreetMap Foundation privacy policy](https://osmfoundation.org/wiki/Privacy_Policy).

**Online terrain, if you agree to it.**

- When a project has no terrain of its own, the 3D view can show the ground from [Mapterhorn](https://mapterhorn.com), a free worldwide elevation service. The application asks first. Nothing is requested until you choose *Show* or pick *Online terrain* as the ground.
- *Show* also applies to projects you open later: those without a terrain or 2D mesh will request terrain when they open. You can change this at any time under *Preferences ▸ 3D View* (*Ask*, *Always*, or *Never*).
- For a project that has a terrain, the View tab's *Beyond the terrain* check box shows online terrain where the project's has no data. It is off until you check it. Only the places the project's terrain does not cover are requested. The choice is saved with the project, and opening that project requests terrain only if your preference is *Always*.
- *Save Online Terrain as Raster* downloads the area you choose once, when you press *Save*, whatever the preference says. The file it writes stays on your computer. Picking *Online terrain (Mapterhorn)* in the Terrain tab's DEM list does the same for the model's area. A terrain profile traced without a terrain raster can download the area around its line the same way, keeping it in memory only while the profile is open: it asks first unless the preference is *Always* or the project shows online terrain, and with *Never* it requests nothing.
- **What Mapterhorn receives** (`tiles.mapterhorn.com`, delivered through Cloudflare), directly from your computer:
  - your IP address;
  - the area you are viewing or saving and the area your model covers, as tile coordinates, which usually shows roughly where your model is;
  - an identifier naming this application and its version.
- It does not receive your model, its file name, your name, or your email address.

**Plugin catalogue, if you turn it on.**

- SWMMVis can show a catalogue of components, plugins and assistant skills (*Tools ▸ Plugins ▸ Browse*). The first time you open it, the application asks. Nothing is requested until you choose *Check now* or *Check daily*. You can change the choice under *Preferences ▸ Network*, and *Work offline* stops it entirely.
- With *Check daily*, the catalogue is requested when you open the Plugins window, at most once a day. It is never requested when the application starts or opens a model.
- **What the catalogue host receives** (`registry.hydrocouple.org`, served by GitHub Pages), directly from your computer:
  - your IP address;
  - the standard details any web request carries, such as the application's name and version.
- The request is for one public file, the catalogue. SWMMVis carries the registry's public key, so it then makes a second request to the same address for another public file, the catalogue's signature, and keeps the catalogue only if the signature holds. Neither request carries an account, an identifier or a query, or anything about you, your computer, your models or which plugins you have.
- **The project receives nothing.** GitHub Pages gives us no record of who requested either file. GitHub handles the request under its own privacy statement.
- **Installing a plugin, when you ask for one.** *Install…* on a listing first shows what would be downloaded, from where, and how large it is. Nothing is requested until you press *Download and check*. SWMMVis then requests each file from the plugin author's release page on GitHub (`github.com`), which passes the request on to GitHub's file servers (`objects.githubusercontent.com` or `release-assets.githubusercontent.com`). SWMMVis refuses to be sent anywhere else.
- **What GitHub receives for a download**, directly from your computer:
  - your IP address;
  - the standard details any web request carries, such as the application's name and version;
  - the address of the file, which shows which plugin and which version you asked for.
- A download carries no account, no cookie and no identifier, and nothing about your computer or your models. GitHub adds one to the file's public download count, which shows how many downloads there were and not who made them. The project receives nothing. *Work offline* stops every download.
- SWMMVis installs only from a catalogue whose signature it has checked, and only a file whose size and SHA-256 are the ones that catalogue lists. It asks you once more, showing what the package holds, before anything is installed. A listing's links open in your web browser only when you click them, and they lead to its author's own pages.
- **An organization can use its own copy.** *Preferences ▸ Network ▸ Catalogue address* takes the address of a copy kept inside your own network. SWMMVis then contacts that address and not ours.
- **Software in the catalogue is not ours unless it says so.** A listing marked *Verified* or *Community* is written and published by someone else. An installed plugin runs with the same rights on your computer as SWMMVis itself. What it does with your data, including any connection it makes, is governed by its author's terms, not by this statement.

**AI providers, if you add one.**

- SWMMVis has no AI service of its own and comes with no connection to one. You can add connections to providers you have an account with, or to a model that runs on your own computer, under *Preferences ▸ AI providers*. *Work offline* stops every connection, including one to a model on your own computer.
- **SWMMVis itself sends one kind of request:** *Test* asks the provider for its list of models. It carries your key and nothing about your models or projects.
- **Extensions send the others,** when you use a feature of theirs that needs an AI model. An extension is separate software, and it decides what to send. For example, an assistant sends your question and the parts of your model it reads to answer it. The extension's own privacy statement says what it sends.
- **You are asked first.** Before an extension uses a connection for the first time, SWMMVis shows the extension, the connection and the address that will receive the data. You can change your answer at any time under *Preferences ▸ AI providers*.
- **What the provider receives**, directly from your computer:
  - your IP address;
  - your key, which identifies your account with that provider;
  - the standard details any web request carries, such as the application's name and version;
  - what the extension sends. This can include parts of your model, its results and pictures of the map, and those can show where a project is or who it is for.
- The provider handles all of this under its own terms, which say how long it keeps it and whether it uses it to train models. Read them, and any agreement you have with your client, before you use a confidential model. With a model on your own computer, nothing leaves it.
- **The project receives nothing**: not your key, not your questions, not the answers, and not whether you use the feature.
- **Your key** is kept in your system's password store (macOS Keychain, Windows Credential Manager, or the desktop's store on Linux). It is never written to settings, project files or logs, and SWMMVis does not give it to extensions. If your computer has no such store, the key is kept only until you close SWMMVis. Removing a connection removes its key.
- **Kept in the application's settings on your computer:** each connection's name, address and model, which extensions may use it, and a count of the tokens each extension used this month.

**Links you click.** The Welcome page and About dialog contain links to the project website (hydrocouple.org) and GitHub. They open in your web browser only when you click them.

**Coordinate data.** The bundled PROJ configuration has network access turned off (`network = off`). It contacts cdn.proj.org only if you enable that yourself, for example with `PROJ_NETWORK=ON`.

**Simulations run locally.** The legacy engine runs as a separate local process, with no network.

**Settings stored on your device** (in the system's application-settings store):

- recently opened files (full paths), window layout, and per-model report and output paths;
- calibration and profile file paths, and table layout;
- recently used WMS and WMTS addresses;
- your plugin catalogue settings: when to check, the catalogue address if you entered one, when it was last checked, and the identifiers of the listings that were in it when you last closed the Plugins window, which is how the window counts new ones. The downloaded catalogue itself is kept as a file in the application's data folder;
- **saved map connections.** Addresses, user names, and custom HTTP headers are stored **in plain text**. Passwords are encrypted with a key derived from your computer's identifier. That protects against casual viewing, not against other software running under your account. Do not put API keys in custom headers on a shared computer.

**Project files (`.oswp`) you save and share.**

- They store map-service addresses and custom HTTP headers **in plain text**, but never passwords.
- **If you put an API key in a map address or header, it will be inside the project file.** Remove it before sharing.
- File paths are saved relative to the project where possible, and in full when the file is on a different drive.

**Other local files.**

- A mesh cache (`.meshcache/`) next to the model.
- Plugins you install from the catalogue, in a `hydrocouple/components` folder in your user account's data folder. Each has a receipt that names the plugin, its version, where it was downloaded from, when, and the SHA-256 of every file. The receipt holds nothing about you, and none of it is sent anywhere. Other HydroCouple software on the same account, such as the OpenSWMM MCP server, reads that folder to find what is installed. If the registry revokes a version you installed, SWMMVis moves its files to a `.revoked` folder there, with the registry's reason, until you delete them. It learns of a revocation from the catalogue it already fetches; no extra request is made and nothing about what you have installed is sent.
- A composition you make with *Analysis ▸ Open in Composer…*, in a `compositions` folder next to the model. It holds the full paths of the model and of its output folder, which can include your account name, so check it before you share it. SWMMVis starts HydroCouple Composer, a separate program on your own computer, and hands it that file and the folders of your installed plugins. SWMMVis sends none of this anywhere.
- Example projects and styles copied into the application's data folder.
- A temporary file for unsaved models.
- Map tiles are cached in memory only, never on disk.
- A log file is written only if you set `SWMM_LOG_FILE`. That log can include the full addresses of map requests, including any key embedded in an address.

---

## 4. Information about contributors

When you contribute to any HydroCouple repository, the project handles the following.

**Your contributions, on GitHub, in public.** This means commits (including the author name and email address your Git client records — you can use a [GitHub-provided no-reply address](https://docs.github.com/account-and-profile/setting-up-and-managing-your-personal-account-on-github/managing-email-preferences/setting-your-commit-email-address)), pull requests, issues, discussions, and comments, together with your GitHub username and public profile. GitHub collects and stores this; we use it to review, accept, and credit contributions.

**Contributor License Agreement records.** Before a contribution can be merged, its author signs the Individual CLA ([CLA.md](./CLA.md)). An organization may also sign the Corporate CLA ([CCLA.md](./CCLA.md)).

- *Signing on GitHub.* Repositories that run the CLA Assistant GitHub Action ([contributor-assistant/github-action](https://github.com/contributor-assistant/github-action)) record your GitHub username, GitHub user ID, the pull request number, and the date and time you signed. The record goes in a file inside that repository (`.github/cla-signatures.json`), so it is **public**. The action runs on GitHub; no other service receives the record. The comment you post to sign is also public on the pull request.
- *Signing by email.* We keep your email, which includes your name, email address, GitHub username, the repository, and the CLA version. We also keep the date we received it and the name of the maintainer who recorded it. The email itself is not published. The public log, [CLA-SIGNATORIES.md](./CLA-SIGNATORIES.md), lists your GitHub username, the CLA version, the date, and the signing method. **It shows your name only if you agree.**
- *Corporate CLA.* We keep the signed agreement, which includes the organization's name and address, the signatory's name and title, and the names, GitHub usernames, and contact email addresses of the employees it designates. The agreement is not published. Whether an organization has a CCLA on file, and which GitHub accounts it covers, may be disclosed where needed to explain why a contribution was accepted.

**Attribution.** If you want to be credited, your name, GitHub username, and any affiliation or ORCID iD you provide may appear in `AUTHORS.md`, `CITATION.cff`, release notes, or documentation.

**Correspondence.** If you email us, we keep the message for as long as needed to deal with it and, where it is a CLA signature or a request under this statement, as a record.

**Why we keep this information, and our legal basis.**

| Information | Purpose | Legal basis (where GDPR / UK GDPR applies) |
|---|---|---|
| Contributions and GitHub identity | Reviewing, accepting, and distributing contributions | Our legitimate interest in running an open-source project, and the contract formed by the CLA |
| CLA and CCLA records | Proving the project has the right to distribute each contribution | Performance of the CLA/CCLA, and our legitimate interest in establishing and defending legal claims |
| Attribution | Crediting your work | Your request, and our legitimate interest in accurate credit |
| Correspondence and requests | Answering you and keeping a record of what was decided | Legitimate interest, and compliance with legal obligations |

We do not use contributor information for marketing, profiling, or automated decision-making.

**How long we keep it.** CLA and CCLA records are kept for as long as any contribution they cover remains part of the project, plus a reasonable period afterwards for limitation purposes. Correspondence that is not a record is deleted when it is no longer needed. Contributions themselves remain in the project's Git history.

**Public means permanent.** Git history, signature files, issues, and pull requests are public and are copied by everyone who clones or forks the repository, and by public archives such as Software Heritage. We can change what the project publishes from now on, but we cannot recall copies that others already hold.

---

## 5. Who receives personal information

- **GitHub, Inc.** hosts the repositories, issues, discussions, the CLA Assistant workflow, and (for the project website) GitHub Pages. GitHub acts under its own privacy statement and is based in the United States.
- **Our email provider** delivers and stores mail sent to the project address.
- **Third-party services you connect the software to** (Section 3) receive what is described there, directly from your device. We are not a party to those exchanges. This includes the AI provider of a connection you add, GitHub Pages as the host of the plugin catalogue, if you turn the catalogue on, and GitHub as the host of a plugin's files, if you install one.
- **Authorities**, only where we are legally required to disclose information.
- **A successor steward.** When the HydroCouple Foundation is incorporated, contributor records will be transferred to it. Records may also be transferred to any later successor that takes over stewardship of the project.

We do not sell personal information, share it for cross-context behavioral advertising, or give it to data brokers.

**International transfers.** The project is run from the United States, and GitHub stores data in the United States. If you are outside the United States, your information is transferred there. For information that GitHub holds, GitHub's transfer mechanisms apply, as described in its privacy statement. For information we hold ourselves, the transfer happens because you chose to contribute to or contact a project based in the United States.

---

## 6. Your rights

Wherever you live, you can ask us to:

- **access** the personal information we hold about you, including a copy in a portable format;
- **correct** it;
- **delete** it;
- **restrict** or **object to** how we use it; and
- **withdraw consent** where we relied on it, for example to display your name in CLA-SIGNATORIES.md.

Email [support@hydrocouple.org](mailto:support@hydrocouple.org). We respond within **one month** of receiving your request. If a request is complex, we may extend that, as the law allows, and will tell you why. Requests are free.

**Verification.** Before acting, we confirm that you control the GitHub account or email address the request is about. We ask for nothing beyond that.

**Limits we will explain if they apply:**

- We cannot remove information from copies of public Git history held by others (Section 4).
- We may decline to delete a CLA or CCLA record while the contribution it covers remains in the project, because the record is what allows the project to distribute that contribution. In that case, we can instead remove your name from public display and, at your request, remove or rewrite your contribution going forward.
- Information that GitHub controls, such as your account and profile, is handled through [GitHub's own privacy controls](https://docs.github.com/site-policy/privacy-policies/github-general-privacy-statement).

**Complaints.** You can also complain to a data protection authority, for example the supervisory authority where you live in the EU/EEA or the Information Commissioner's Office in the UK. We would appreciate the chance to resolve your concern first.

---

## 7. Security and incidents

Project records are kept in access-controlled accounts, and access is limited to the people who need it to run the project. If we learn of a security incident affecting personal information we hold, we will assess it promptly. We will notify the people affected, and any authority we are required to notify, within the time the law requires.

To report a security vulnerability in the software itself, email [support@hydrocouple.org](mailto:support@hydrocouple.org) instead of opening a public issue.

---

## 8. Children

The software and the project are not directed at children. We do not knowingly collect personal information from anyone under 16. Signing the CLA requires legal capacity to enter into the agreement.

---

## 9. Changes to this statement

We will update this statement when the software's behavior or the project's practices change, and when the HydroCouple Foundation is incorporated. The version and date at the top tell you when it last changed, and the repository's Git history records every change. If we make a material change that affects contributor information we already hold, we will announce it in the repository before it takes effect.

---

*Copyright © 2026 HydroCouple Foundation. **The HydroCouple Foundation has not yet been formed.** Until it is incorporated and the rights are formally assigned to it, the copyright and other intellectual property the Foundation will hold in this project are held by Caleb Buahin (GitHub: [@cbuahin](https://github.com/cbuahin)), its Executive Director, who holds them on the Foundation's behalf. Contributions from other contributors stay owned by their authors and are licensed to the project under [CLA.md](./CLA.md) and [CCLA.md](./CCLA.md).*
