#include "../shell/main_window.hpp"

void Window::build_review(){
        auto* review=create_page("Duplicate Review","duplicateReviewPage",DesktopGlyph::Duplicate);
        auto* review_actions=create_section(review,"Library evidence");
        auto* scan=create_action_button(review_actions,"Scan and review","scanLibrary",0,0);
        mark_primary(scan);
        auto* reopen=create_action_button(review_actions,"Open review database","openReview",0,1);
        auto* start_review=required_control("startDashboardReview");
        auto* open_report=required_control("openDashboardReview");
        auto* navigation=navigation_;
        connect(start_review,&QPushButton::clicked,this,[navigation,scan]{navigation->setCurrentRow(1);scan->click();});
        connect(open_report,&QPushButton::clicked,this,[navigation,reopen]{navigation->setCurrentRow(1);reopen->click();});
        create_action_button(review_actions,"Compare previews","comparePreviews",1,0);
        create_action_button(review_actions,"Selected file quality","selectedQuality",1,1);
        create_action_button(review_actions,"Keeper recommendations","keeperRecommendations",2,0);
        groups_->setObjectName("reviewGroups");
        groups_->setHeaderLabels({"Category","Group","Archive candidate","Keeper"});
        groups_->setSelectionMode(QAbstractItemView::SingleSelection);
        groups_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        groups_->setAlternatingRowColors(true);
        groups_->setUniformRowHeights(true);
        groups_->header()->setSectionResizeMode(QHeaderView::Interactive);
        groups_->header()->resizeSection(0,100);
        groups_->header()->resizeSection(1,80);
        groups_->header()->resizeSection(2,310);
        review->addWidget(groups_,1);
        auto* pagination=new QHBoxLayout;
        previous_->setObjectName("previousReviewPage");
        next_->setObjectName("nextReviewPage");
        pagination->addWidget(previous_);
        pagination->addWidget(page_label_);
        pagination->addWidget(next_);
        pagination->addStretch();
        review->addLayout(pagination);
        previous_->setEnabled(false);
        next_->setEnabled(false);
        connect(previous_,&QPushButton::clicked,this,[this]{page_offset_=std::max<qint64>(0,page_offset_-page_size_);load_groups();});
        connect(next_,&QPushButton::clicked,this,[this]{page_offset_+=page_size_;load_groups();});
        auto* review_transactions=create_section(review,"Explicit archive approval");
        create_action_button(review_transactions,"Review selected archive","archiveSelected",0,0);
        create_action_button(review_transactions,"Archive exact group","archiveExactGroup",0,1);
}

