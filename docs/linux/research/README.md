# Linux research notes

Research for the Linux build: read-only findings, with sources, that feed decisions in [../DECISIONS.md](../DECISIONS.md). Each note cites its sources and marks guesses. Nothing in a note is decided until DECISIONS.md records it.

- [archive-and-manuals.md](archive-and-manuals.md): archive browsing and the manual viewer on the Linux alpha (OA-16): libarchive, Poppler out of process, PDFium and MuPDF compared.
- [media-decode.md](media-decode.md): video and music decoding for the Linux alpha (OA-24): RK3566 hardware decode on mainline, FFmpeg's request-API status, the KMS/GBM hand-off, licensing, Buildroot, and the platform-layer mapping of Nano's Android media code. OA-64 (A59) since put hardware decoding in from the start: [../video-decode.md](../video-decode.md).
- [portmaster.md](portmaster.md): PortMaster on Thimsy Linux (OA-22): how it runs ports, what Thimsy Base must provide, card and image layout, licences, risks and a staged plan.
