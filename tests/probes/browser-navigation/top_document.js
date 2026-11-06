// A document Chrome synthesizes at the top level: run on the response itself (routes in tests/http_routes/browser-navigation.py).
return {
  html: document.documentElement.outerHTML.split(location.origin).join('ORIGIN'),
  title: document.title,
  type: document.contentType,
  characterSet: document.characterSet,
  compatMode: document.compatMode,
  doctype: document.doctype === null ? null : document.doctype.name,
};
