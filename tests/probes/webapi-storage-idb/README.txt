Chrome probes of webapi-storage-idb, captured with Chrome 157.0.8103.80 (headless, through tools/chrome/chrome_ref.mjs --probe).
  storage.js        Web Storage and StorageManager: key order, coercions, quota error, storage events across a srcdoc frame.
  storage_quota.js  the exact localStorage quota (5,242,880 UTF-16 code units of key plus value).
  indexeddb.js      IndexedDB: interface shapes, error names and messages, open/upgrade/versionchange orders, request and
                    transaction event orders, cursors, indexes.
Each runs on its sibling <name>.html (a file: page; storage and IndexedDB are denied on about:blank). Ours is produced with
`html_render --probe <name>.js --out ours.json`. Known differences: localStorage key order (Chrome enumerates in hash order,
this engine in insertion order), usageDetails and getDirectory on StorageManager, srcdoc iframes of file: pages (the engine gives
them an opaque storage key), DOMException/TypeError texts of the bindings generator (integer conversion, illegal constructor),
IDBVersionChangeEvent.dataLoss.
