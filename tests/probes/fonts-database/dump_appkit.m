// Dumps NSFontManager's view of the installed fonts: one line per family member,
//   family <TAB> PostScript name <TAB> style name <TAB> AppKit weight (0-15) <TAB> NSFontTraitMask
// in availableFontFamilies / availableMembersOfFontFamily order. src/fonts/mac/appkit_members.tsv is this output; it
// supplies the AppKit weight and trait inputs of Blink's FontMatcherMac for the system fonts (ARCHITECTURE.md section 11
// "Matching"): the weight AppKit assigns to a face is not derivable from the font tables alone (Hiragino Sans W5 is
// weight 6 + bold trait, Helvetica Neue Thin is weight 3 + a private trait bit, ...).
//   clang -fobjc-arc -framework AppKit dump_appkit.m -o dump_appkit && ./dump_appkit > src/fonts/mac/appkit_members.tsv
#import <AppKit/AppKit.h>

int main(void) {
  @autoreleasepool {
    NSFontManager* fm = [NSFontManager sharedFontManager];
    for (NSString* family in [fm availableFontFamilies]) {
      for (NSArray* member in [fm availableMembersOfFontFamily:family]) {
        printf("%s\t%s\t%s\t%d\t%u\n", [family UTF8String], [[member objectAtIndex:0] UTF8String],
               [[member objectAtIndex:1] UTF8String], [[member objectAtIndex:2] intValue],
               [[member objectAtIndex:3] unsignedIntValue]);
      }
    }
  }
  return 0;
}
