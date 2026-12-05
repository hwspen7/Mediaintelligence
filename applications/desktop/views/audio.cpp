#include "../shell/main_window.hpp"

void Window::build_audio(){
        auto* audio=create_page("Audio Analysis","audioAnalysisPage",DesktopGlyph::Audio);
        auto* audio_actions=create_section(audio,"Audio evidence");
        auto* audio_scan=create_action_button(audio_actions,"Audio library review","scanAudioLibrary",0,0);
        mark_primary(audio_scan);
        create_action_button(audio_actions,"Audio evidence","openAudioEvidence",0,1);
        create_action_button(audio_actions,"Audio quality","audioQuality",1,0);
        auto* advanced=create_action_button(audio_actions,"More audio analysis...","advancedAudio",2,0);
        connect(advanced,&QPushButton::clicked,this,[this]{open_advanced_analysis(2);});
#ifdef MEDIA_AUDIO_PLAYBACK
        create_action_button(audio_actions,"Audio A/B audition","audioAudition",1,1);
#endif
        audio->addStretch();

}

