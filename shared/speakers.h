/* How AnathemaHDA and the driver of a laptop's speaker amplifier (AnathemaTAS) find each other, whichever starts first: two
 * properties of the resource service. AnathemaHDA says there whether its output runs, and then calls the amplifier's
 * driver, if there is one, with callPlatformFunction(kAnaSpeakersPlay): it looks for itself. */
#pragma once
#define kAnaSpeakersPlay "AnathemaSpeakersPlay"         /* a boolean */
#define kAnaSpeakerAmp "AnathemaSpeakerAmp"             /* an IOService */
