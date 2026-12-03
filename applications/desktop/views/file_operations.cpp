#include "../shell/main_window.hpp"

void Window::build_file_operations(){
        auto* transactions=create_page("File Operations","fileOperationsPage",DesktopGlyph::Files);
        auto* rename_actions=create_section(transactions,"Rename");
        auto* rename=create_action_button(rename_actions,"Batch rename","batchRename",0,0);
        mark_primary(rename);
        create_action_button(rename_actions,"Undo rename","undoRename",0,1);
        auto* recovery_actions=create_section(transactions,"Archive and recovery");
        create_action_button(recovery_actions,"Undo recorded archive","undoArchive",0,0);
        create_action_button(recovery_actions,"Recovery status","recoveryStatus",0,1);
        auto* transfer_actions=create_section(transactions,"Cross-volume operations");
        create_action_button(transfer_actions,"Cross-volume plan","crossVolumePlan",0,0);
        create_action_button(transfer_actions,"Cross-volume operation","crossVolumeOperation",0,1);
        transactions->addStretch();

}

