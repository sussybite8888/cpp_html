// navigator.userAgentData needs a secure context: this runs on ua_data.html, a file: page.
const data = navigator.userAgentData;
return {secure: isSecureContext, origin, brands: data.brands, mobile: data.mobile, platform: data.platform, json: data.toJSON(),
  frozen: Object.isFrozen(data.brands), same: data.brands === data.brands, str: Object.prototype.toString.call(data),
  high: await data.getHighEntropyValues(['architecture', 'bitness', 'brands', 'formFactors', 'fullVersionList', 'mobile', 'model', 'platform', 'platformVersion', 'uaFullVersion', 'wow64', 'bogus']),
  highEmpty: await data.getHighEntropyValues([]), proto: Object.getOwnPropertyNames(NavigatorUAData.prototype),
  register: typeof navigator.registerProtocolHandler, isExtended: screen.isExtended, screenOnchange: screen.onchange,
  scrollResult: await window.scrollTo(0, 0), scrollResult2: await window.scrollBy({top: 0}),
  registerBad: (() => { try { navigator.registerProtocolHandler('nope', 'https://a/%s'); return 'no throw'; } catch (e) { return e.name; } })(),
  crypto: {uuid: typeof crypto.randomUUID(), len: crypto.getRandomValues(new Uint8Array(4)).length}};
