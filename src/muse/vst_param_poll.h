//=========================================================
//  MusE
//  Linux Music Editor
//
//  vst_param_poll.h
//
//  This program is free software; you can redistribute it and/or
//  modify it under the terms of the GNU General Public License
//  as published by the Free Software Foundation; version 2 of
//  the License, or (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, write to the Free Software
//  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
//
//=========================================================

#ifndef __VST_PARAM_POLL_H__
#define __VST_PARAM_POLL_H__

namespace MusECore {

//---------------------------------------------------------
//   VstParamPoller
//
//   Linux VST plugins do not always tell the host when a
//    parameter changes (for example the plugin's own midi
//    learn assignments, or a program change), so the host
//    reads the parameters in the audio thread to find out.
//   Reading a parameter of a bridged plugin (yabridge, LinVst,
//    etc. running a Windows plugin in Wine) is a round trip
//    to another process, which makes reading all of them in
//    every cycle very expensive.
//   This decides which parameters to read in a cycle, according
//    to the configured mode (MusEGlobal::VstParamPollMode)
//    for native or bridged plugins.
//   Only used from the audio thread.
//---------------------------------------------------------

class VstParamPoller {
    // The next parameter to read in Reduced mode.
    unsigned long _next;
    // Accumulated fractional number of parameters to read in Reduced mode.
    double _carry;

    // Returns the number of parameters to read in this cycle, starting at first
    //  and wrapping around at nparams.
    unsigned long schedule(unsigned long nparams, unsigned long nframes, bool bridged, unsigned long *first);

  public:
    VstParamPoller() : _next(0), _carry(0.0) { }

    // Calls func(k) for each parameter index k that should be read in this cycle.
    template <typename F>
    void poll(unsigned long nparams, unsigned long nframes, bool bridged, F func)
    {
      unsigned long k = 0;
      const unsigned long count = schedule(nparams, nframes, bridged, &k);
      for(unsigned long i = 0; i < count; ++i)
      {
        func(k);
        if(++k >= nparams)
          k = 0;
      }
    }
};

} // namespace MusECore

#endif
