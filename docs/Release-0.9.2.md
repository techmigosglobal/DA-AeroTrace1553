# AeroTrace 1553 v0.9.2

- CSV Viewer uses the same page lifecycle as the live workspaces. Recording continues while you open or filter a saved CSV, and **Stop & Save** stays available from the viewer.
- **Recording Setup** sits below **Device Setup**. Choose a run name, folder, and format and preview both CSV filenames. Each output folder keeps a separate run sequence. A finished run keeps its number if CSV export needs a retry.
- The CSV folder receives the channel CSVs. Raw ATD files, integrity reports, and recording metadata are kept in the recording archive under local app data. Use **Sessions & Replay** to open either the recording folder or its report, and use **Recover Recording** to finish an interrupted export.
