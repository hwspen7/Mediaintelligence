#include "../shell/main_window.hpp"

QPushButton* Window::required_control(const QString& key)const{
    auto* control=findChild<QPushButton*>(key);
    if(!control)qFatal("Missing desktop command target: %s",qPrintable(key));
    return control;
}

QVBoxLayout* Window::create_page(const QString& name,const QString& key,DesktopGlyph glyph){
            auto* widget=new QWidget;
            widget->setObjectName(key);
            auto* column=new QVBoxLayout(widget);
            column->setContentsMargins(key=="overviewPage"?0:18,key=="overviewPage"?0:16,key=="overviewPage"?0:18,key=="overviewPage"?0:16);
            column->setSpacing(10);
            if(key!="overviewPage"){
                auto* title=new QLabel(name);
                title->setObjectName("pageTitle");
                column->addWidget(title);
            }
            pages_->addWidget(widget);
            auto* nav_item=new QListWidgetItem(desktop_icon(glyph,QColor("#771719")),QString(),navigation_);
            nav_item->setToolTip(name);
            nav_item->setData(Qt::AccessibleTextRole,name);
            nav_item->setSizeHint(QSize(42,42));
            return column;
}

QGridLayout* Window::create_section(QVBoxLayout* column,const QString& name){
            auto* group=new QGroupBox(name);
            auto* grid=new QGridLayout(group);
            grid->setColumnStretch(0,1);
            grid->setColumnStretch(1,1);
            column->addWidget(group);
            return grid;
}

QPushButton* Window::create_action_button(QGridLayout* grid,const QString& label,const QString& key,int row,int col){
            auto* button=new QPushButton(label);
            button->setObjectName(key);
            button->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
            button->setMinimumHeight(31);
            grid->addWidget(button,row,col);
            return button;
}

QVBoxLayout* Window::create_surface(QVBoxLayout* parent_layout,const QString& name){
            auto* frame=new QFrame;
            frame->setObjectName("surface");
            auto* column=new QVBoxLayout(frame);
            column->setContentsMargins(13,11,13,11);
            column->setSpacing(8);
            auto* label=new QLabel(name);
            label->setObjectName("sectionTitle");
            column->addWidget(label);
            parent_layout->addWidget(frame);
            return column;
}

void Window::mark_primary(QPushButton* button){button->setProperty("role","primary");}
