#include "../shell/main_window.hpp"

void Window::build_image(){
        auto* image=create_page("Image Analysis","imageAnalysisPage",DesktopGlyph::Image);
        auto* image_actions=create_section(image,"Image evidence");
        auto* maps=create_action_button(image_actions,"Image heatmaps","imageHeatmaps",0,0);
        mark_primary(maps);
        create_action_button(image_actions,"Native pixel precision","imagePrecision",0,1);
        auto* advanced=create_action_button(image_actions,"More image analysis...","advancedImage",1,0);
        connect(advanced,&QPushButton::clicked,this,[this]{open_advanced_analysis(0);});
        auto* image_note=new QLabel("Analysis is read-only. Forensic scores and heatmaps do not establish authenticity.");
        image_note->setWordWrap(true);
        image->addWidget(image_note);
        image->addStretch();

}

