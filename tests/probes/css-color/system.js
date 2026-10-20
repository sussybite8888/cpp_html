// css-color: Chrome's computed system colors (CSS Color 4 §6.2/§6.3 and -webkit- aliases) in the light and dark schemes.
const names = ['AccentColor','AccentColorText','ActiveText','ButtonBorder','ButtonFace','ButtonText','Canvas','CanvasText','Field','FieldText','GrayText','Highlight','HighlightText','LinkText','Mark','MarkText','SelectedItem','SelectedItemText','VisitedText',
'ActiveBorder','ActiveCaption','AppWorkspace','Background','ButtonHighlight','ButtonShadow','CaptionText','InactiveBorder','InactiveCaption','InactiveCaptionText','InfoBackground','InfoText','Menu','MenuText','Scrollbar','ThreeDDarkShadow','ThreeDFace','ThreeDHighlight','ThreeDLightShadow','ThreeDShadow','Window','WindowFrame','WindowText',
'-webkit-link','-webkit-activelink','-webkit-focus-ring-color','-webkit-text','-internal-quirk-inherit','-webkit-control-background','-internal-light-dark'];
const host = document.createElement('div'); document.body.appendChild(host);
const el = document.createElement('div'); host.appendChild(el);
const out = [];
for (const n of names) {
  el.style.color = ''; el.style.color = n;
  if (el.style.color === '') { out.push(n + '\t\t'); continue; }   // not a color: empty cells
  host.style.colorScheme = 'light'; const l = getComputedStyle(el).color;
  host.style.colorScheme = 'dark'; const d = getComputedStyle(el).color;
  out.push([n, l, d].join('\t'));
}
// One tab-separated row per name: name, light, dark (empty cells when Chrome rejects the name).
return out.join('\n');   // newline-separated rows, so the reference file is data rather than lines of code
