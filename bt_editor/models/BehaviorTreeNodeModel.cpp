#include "BehaviorTreeNodeModel.hpp"
#include "bt_editor/XML_utilities.hpp"
#include <QBoxLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSizePolicy>
#include <QLineEdit>
#include <QComboBox>
#include <QDebug>
#include <QFile>
#include <QFont>
#include <QApplication>
#include <QJsonDocument>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTabWidget>

const int MARGIN = 10;
const int DEFAULT_LINE_WIDTH  = 100;
const int DEFAULT_FIELD_WIDTH = 50;
const int DEFAULT_LABEL_WIDTH = 50;
const QString INVALID_ATTRIBUTE_STYLE = "color: #ffe2e6; background: #8d2536; padding: 2px;";

BehaviorTreeDataModel::BehaviorTreeDataModel(const NodeModel &model):
    _params_widget(nullptr),
    _uid( GetUID() ),
    _model(model),
    _icon_renderer(nullptr),
    _style_caption_color( QtNodes::NodeStyle().FontColor ),
    _style_caption_alias( model.registration_ID )
{
    readStyle();
    _main_widget = new QFrame();
    _line_edit_name = new QLineEdit(_main_widget);
    _params_widget = new QFrame();

    _main_layout = new QVBoxLayout(_main_widget);
    _main_widget->setLayout( _main_layout );

    auto capt_layout = new QHBoxLayout();

    _caption_label = new QLabel();
    _caption_logo_left  = new QFrame();
    _caption_logo_right = new QFrame();
    _caption_logo_left->setFixedSize( QSize(0,20) );
    _caption_logo_right->setFixedSize( QSize(0,20) );
    _caption_label->setFixedHeight(20);

    _caption_logo_left->installEventFilter(this);

    QFont capt_font = _caption_label->font();
    capt_font.setPointSize(12);
    _caption_label->setFont(capt_font);

    capt_layout->addWidget(_caption_logo_left, 0, Qt::AlignRight);
    capt_layout->addWidget(_caption_label, 0, Qt::AlignHCenter );
    capt_layout->addWidget(_caption_logo_right, 0, Qt::AlignLeft);

    _main_layout->addLayout( capt_layout );
    _main_layout->addWidget( _line_edit_name );

    _main_layout->setContentsMargins(0, 0, 0, 0);
    _main_layout->setSpacing(2);

    //----------------------------
    _line_edit_name->setAlignment( Qt::AlignCenter );
    _line_edit_name->setText( _instance_name );
    _line_edit_name->setFixedWidth( DEFAULT_LINE_WIDTH );

    _main_widget->setAttribute(Qt::WA_NoSystemBackground);

    _line_edit_name->setStyleSheet("color: white; "
                                   "background-color: transparent;"
                                   "border: 0px;");

    //--------------------------------------
    _form_layout = new QFormLayout( _params_widget );
    _form_layout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    _main_layout->addWidget(_params_widget);
    _params_widget->setStyleSheet("color: white;");

    _form_layout->setHorizontalSpacing(4);
    _form_layout->setVerticalSpacing(2);
    _form_layout->setContentsMargins(0, 0, 0, 0);

    PortDirection preferred_port_types[3] = { PortDirection::INPUT,
                                              PortDirection::OUTPUT,
                                              PortDirection::INOUT};

    for(int pref_index=0; pref_index < 3; pref_index++)
    {
        for(const auto& port_it: model.ports )
        {
            auto preferred_direction = preferred_port_types[pref_index];
            if( port_it.second.direction != preferred_direction )
            {
                continue;
            }

            QString description = port_it.second.description;
            QString label = port_it.first;
            if( preferred_direction == PortDirection::INPUT)
            {
                label.prepend("[IN] ");
                if( description.isEmpty())
                {
                    description="[INPUT]";
                }
                else{
                    description.prepend("[INPUT]: ");
                }
            }
            else if( preferred_direction == PortDirection::OUTPUT){
                label.prepend("[OUT] ");
                if( description.isEmpty())
                {
                    description="[OUTPUT]";
                }
                else{
                    description.prepend("[OUTPUT]: ");
                }
            }

            GrootLineEdit* form_field = new GrootLineEdit();
            form_field->setAlignment( Qt::AlignHCenter);
            form_field->setMaximumWidth(140);
            form_field->setText( port_it.second.default_value );

            connect(form_field, &GrootLineEdit::doubleClicked,
                    this, [this,form_field]()
                    { emit this->portValueDoubleChicked(form_field); });

            connect(form_field, &GrootLineEdit::lostFocus,
                    this, [this]()
                    { emit this->portValueDoubleChicked(nullptr); });

            QLabel* form_label  =  new QLabel( label, _params_widget );
            form_label->setProperty("portDescription", description);
            const auto warning = NodeAttributeWarning(model, port_it.first, {});
            if (!warning.isEmpty())
            {
                form_label->setStyleSheet(INVALID_ATTRIBUTE_STYLE);
            }
            form_label->setToolTip(warning.isEmpty() ? description : warning);

            form_field->setMinimumWidth(DEFAULT_FIELD_WIDTH);

            _ports_widgets.insert( std::make_pair( port_it.first, form_field) );

            form_field->setStyleSheet("color: rgb(30,30,30); "
                                      "background-color: rgb(200,200,200); "
                                      "border: 0px; ");

            _form_layout->addRow( form_label, form_field );

            auto paramUpdated = [this,label,form_field]()
            {
                this->parameterUpdated(label,form_field);
            };

            if(auto lineedit = dynamic_cast<QLineEdit*>( form_field ) )
            {
                connect(lineedit, &QLineEdit::textChanged, this, [this, key = port_it.first]() {
                    _explicit_ports.insert(key);
                });
                connect( lineedit, &QLineEdit::editingFinished, this, paramUpdated );
                connect( lineedit, &QLineEdit::editingFinished,
                         this, &BehaviorTreeDataModel::updateNodeSize);
            }
            else if( auto combo = dynamic_cast<QComboBox*>( form_field ) )
            {
                connect( combo, &QComboBox::currentTextChanged, this, paramUpdated);
            }
        }
    }
    _params_widget->adjustSize();

    capt_layout->setSizeConstraint(QLayout::SizeConstraint::SetMaximumSize);
    _main_layout->setSizeConstraint(QLayout::SizeConstraint::SetMaximumSize);
    _form_layout->setSizeConstraint(QLayout::SizeConstraint::SetMaximumSize);
    //--------------------------------------
    connect( _line_edit_name, &QLineEdit::editingFinished,
             this, [this]()
    {
        setInstanceName( _line_edit_name->text() );
    });
}

BehaviorTreeDataModel::~BehaviorTreeDataModel()
{

}

BT::NodeType BehaviorTreeDataModel::nodeType() const
{
    return _model.type;
}

void BehaviorTreeDataModel::initWidget()
{
    if( _style_icon.isEmpty() == false )
    {
        _caption_logo_left->setFixedWidth( 20 );
        _caption_logo_right->setFixedWidth( 1 );

        QFile file(_style_icon);
        if(!file.open(QIODevice::ReadOnly))
        {
            qDebug()<<"file not opened: "<< _style_icon;
            file.close();
        }
        else {
            QByteArray ba = file.readAll();
            QByteArray new_color_fill = QString("fill:%1;").arg( _style_caption_color.name() ).toUtf8();
            ba.replace("fill:#ffffff;", new_color_fill);
            _icon_renderer =  new QSvgRenderer(ba, this);
        }
    }

    _caption_label->setText( _style_caption_alias );

    QPalette capt_palette = _caption_label->palette();
    capt_palette.setColor(_caption_label->backgroundRole(), Qt::transparent);
    capt_palette.setColor(_caption_label->foregroundRole(), _style_caption_color);
    _caption_label->setPalette(capt_palette);

    _caption_logo_left->adjustSize();
    _caption_logo_right->adjustSize();
    _caption_label->adjustSize();

    updateNodeSize();
}

unsigned int BehaviorTreeDataModel::nPorts(QtNodes::PortType portType) const
{
    if( portType == QtNodes::PortType::Out)
    {
        if( nodeType() == NodeType::ACTION || nodeType() == NodeType::CONDITION )
        {
            return 0;
        }
        else{
            return 1;
        }
    }
    else if( portType == QtNodes::PortType::In )
    {
        return (_model.registration_ID == "Root") ? 0 : 1;
    }
    return 0;
}

NodeDataModel::ConnectionPolicy BehaviorTreeDataModel::portOutConnectionPolicy(QtNodes::PortIndex) const
{
    return ( nodeType() == NodeType::DECORATOR || _model.registration_ID == "Root") ? ConnectionPolicy::One : ConnectionPolicy::Many;
}

void BehaviorTreeDataModel::updateNodeSize()
{
    int caption_width = _caption_label->width();
    caption_width += _caption_logo_left->width() + _caption_logo_right->width();
    int line_edit_width =  caption_width;

    if( _line_edit_name->isHidden() == false)
    {
        QFontMetrics fm = _line_edit_name->fontMetrics();
        const QString& txt = _line_edit_name->text();
        int text_width = fm.boundingRect(txt).width();
        line_edit_width = std::max( line_edit_width, text_width + MARGIN);
    }

    //----------------------------
    int field_colum_width = DEFAULT_LABEL_WIDTH;
    int label_colum_width = 0;

    for(int row = 0; row< _form_layout->rowCount(); row++)
    {
        auto label_widget = _form_layout->itemAt(row, QFormLayout::LabelRole)->widget();
        auto field_widget = _form_layout->itemAt(row, QFormLayout::FieldRole)->widget();
        if(auto field_line_edit = dynamic_cast<QLineEdit*>(field_widget))
        {
            QFontMetrics fontMetrics = field_line_edit->fontMetrics();
            QString text = field_line_edit->text();
            int text_width = fontMetrics.boundingRect(text).width();
            field_colum_width = std::max( field_colum_width, text_width + MARGIN);
        }
        label_colum_width = std::max(label_colum_width, label_widget->width());
    }

    field_colum_width = std::max( field_colum_width,
                                  line_edit_width - label_colum_width - _form_layout->spacing());

    for(int row = 0; row< _form_layout->rowCount(); row++)
    {
        auto field_widget = _form_layout->itemAt(row, QFormLayout::FieldRole)->widget();
        if(auto field_line_edit = dynamic_cast<QLineEdit*>(field_widget))
        {
            field_line_edit->setFixedWidth( field_colum_width );
        }
    }
    line_edit_width = std::max( line_edit_width, label_colum_width + field_colum_width );
    _line_edit_name->setFixedWidth( line_edit_width);

    _params_widget->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    _params_widget->adjustSize();

    _main_widget->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    _main_widget->adjustSize();

    //----------------------------

    emit embeddedWidgetSizeUpdated();
}

QtNodes::NodeDataType BehaviorTreeDataModel::dataType(QtNodes::PortType, QtNodes::PortIndex) const
{
    return NodeDataType {"", ""};
}

std::shared_ptr<QtNodes::NodeData> BehaviorTreeDataModel::outData(QtNodes::PortIndex)
{
    return nullptr;
}

void BehaviorTreeDataModel::readStyle()
{
    QFile style_file(":/NodesStyle.json");

    if (!style_file.open(QIODevice::ReadOnly))
    {
        qWarning("Couldn't open NodesStyle.json");
        return;
    }

    QByteArray bytearray =  style_file.readAll();
    style_file.close();
    QJsonParseError error;
    QJsonDocument json_doc( QJsonDocument::fromJson( bytearray, &error ));

    if(json_doc.isNull()){
        qDebug()<<"Failed to create JSON doc: " << error.errorString();
        return;
    }
    if(!json_doc.isObject()){
        qDebug()<<"JSON is not an object.";
        return;
    }

    QJsonObject toplevel_object = json_doc.object();

    if(toplevel_object.isEmpty()){
        qDebug()<<"JSON object is empty.";
        return;
    }
    QString model_type_name( QString::fromStdString(toStr(_model.type)) );

    for (const auto& model_name: { model_type_name, _model.registration_ID} )
    {
        if( toplevel_object.contains(model_name) )
        {
            auto category_style = toplevel_object[ model_name ].toObject() ;
            if( category_style.contains("icon"))
            {
                _style_icon = category_style["icon"].toString();
            }
            if( category_style.contains("caption_color"))
            {
                _style_caption_color = category_style["caption_color"].toString();
            }
            if( category_style.contains("caption_alias"))
            {
                _style_caption_alias = category_style["caption_alias"].toString();
            }
        }
    }
}

const QString& BehaviorTreeDataModel::registrationName() const
{
    return _model.registration_ID;
}

const QString &BehaviorTreeDataModel::instanceName() const
{
    return _instance_name;
}

PortsMapping BehaviorTreeDataModel::getCurrentPortMapping(bool explicit_only) const
{
    PortsMapping out = _extra_port_mapping;

    for(const auto& it: _ports_widgets)
    {
        const auto& label = it.first;
        if (explicit_only && _explicit_ports.count(label) == 0)
        {
            continue;
        }
        const auto& value = it.second;

        if(auto linedit = dynamic_cast<QLineEdit*>( value ) )
        {
            out.insert( std::make_pair( label, linedit->text() ) );
        }
        else if( auto combo = dynamic_cast<QComboBox*>( value ) )
        {
            out.insert( std::make_pair( label, combo->currentText() ) );
        }
    }
    return out;
}

QJsonObject BehaviorTreeDataModel::save() const
{
    QJsonObject modelJson;
    modelJson["name"]  = registrationName();
    modelJson["alias"] = instanceName();

    QJsonObject ports;
    for (const auto& [key, value] : getCurrentPortMapping(true))
    {
        ports[key] = value;
    }
    modelJson["ports"] = ports;

    return modelJson;
}

void BehaviorTreeDataModel::restore(const QJsonObject &modelJson)
{
    if( registrationName() != modelJson["name"].toString() )
    {
        throw std::runtime_error(" error restoring: different registration_name");
    }
    QString alias = modelJson["alias"].toString();
    setInstanceName( alias );

    _explicit_ports.clear();
    _extra_port_mapping.clear();
    for (const auto& [key, row] : _extra_port_rows)
    {
        _form_layout->removeRow(row);
    }
    _extra_port_rows.clear();
    auto ports = modelJson["ports"].toObject();
    for (auto it = ports.constBegin(); it != ports.constEnd(); ++it)
    {
        setPortMapping(it.key(), it.value().toString());
    }
}

void BehaviorTreeDataModel::lock(bool locked)
{
    _line_edit_name->setEnabled( !locked );

    for(const auto& it: _ports_widgets)
    {
        const auto& field_widget = it.second;

        if(auto lineedit = dynamic_cast<QLineEdit*>( field_widget  ))
        {
            lineedit->setReadOnly( locked );
        }
        else if(auto combo = dynamic_cast<QComboBox*>( field_widget ))
        {
            combo->setEnabled( !locked );
        }
    }
}

void BehaviorTreeDataModel::setPortMapping(const QString &port_name, const QString &value)
{
    _explicit_ports.insert(port_name);
    auto it = _ports_widgets.find(port_name);
    if( it != _ports_widgets.end() )
    {
        if( auto lineedit = dynamic_cast<QLineEdit*>(it->second) )
        {
            lineedit->setText(value);
        }
        else if( auto combo = dynamic_cast<QComboBox*>(it->second) )
        {
            int index = combo->findText(value);
            if( index == -1 ){
                qDebug() << "error, combo value "<< value << " not found";
            }
            else{
                combo->setCurrentIndex(index);
            }
        }
    }
    else{
        _extra_port_mapping[port_name] = value;
        refreshExtraPortRow(port_name);
    }
}

void BehaviorTreeDataModel::refreshExtraPortRow(const QString& name)
{
    const auto value = _extra_port_mapping.find(name);
    const auto row = _extra_port_rows.find(name);
    const bool is_script = IsScriptAttribute(name);
    const auto warning = value != _extra_port_mapping.end() && (is_script || _validate_ports)
                             ? NodeAttributeWarning(_model, name, value->second) : QString();
    if (value == _extra_port_mapping.end() || (!is_script && warning.isEmpty()))
    {
        if (row != _extra_port_rows.end())
        {
            _form_layout->removeRow(row->second);
            _extra_port_rows.erase(row);
        }
        return;
    }
    auto* label = (row == _extra_port_rows.end()) ? new QLabel(_params_widget) : row->second;
    label->setTextFormat(Qt::PlainText);
    const auto display = value->second.simplified();
    label->setText(display.size() > 45 ? display.left(44) + QChar(0x2026) : display);
    label->setToolTip(warning.isEmpty() ? value->second : warning);
    label->setStyleSheet(warning.isEmpty()
                             ? "color: #e8edf5; background: #455369; padding: 2px;"
                             : INVALID_ATTRIBUTE_STYLE);
    if (row == _extra_port_rows.end())
    {
        _form_layout->addRow(name, label);
        _extra_port_rows.emplace(name, label);
    }
    if (auto* title = _form_layout->labelForField(label))
    {
        title->setToolTip(label->toolTip());
        title->setStyleSheet(warning.isEmpty() ? QString() : INVALID_ATTRIBUTE_STYLE);
    }
}

void BehaviorTreeDataModel::setPortValidationEnabled(bool enabled)
{
    if (_validate_ports == enabled)
    {
        return;
    }
    _validate_ports = enabled;
    for (const auto& [name, field] : _ports_widgets)
    {
        const auto warning = enabled ? NodeAttributeWarning(_model, name, {}) : QString();
        if (auto* title = _form_layout->labelForField(field))
        {
            title->setStyleSheet(warning.isEmpty() ? QString() : INVALID_ATTRIBUTE_STYLE);
            title->setToolTip(warning.isEmpty() ? title->property("portDescription").toString() : warning);
        }
    }
    for (const auto& [name, _] : _extra_port_mapping)
    {
        refreshExtraPortRow(name);
    }
    updateNodeSize();
}

void BehaviorTreeDataModel::removeExtraMapping(const QString& name)
{
    _extra_port_mapping.erase(name);
    _explicit_ports.erase(name);
    refreshExtraPortRow(name);
}

void BehaviorTreeDataModel::addAttributeActions(QMenu* menu)
{
    if (registrationName() == "Root")
    {
        return;
    }
    connect(menu->addAction(tr("Edit node scripts…")), &QAction::triggered, this,
            [this, parent = menu->parentWidget()] { editScripts(parent); });
    if (!_validate_ports)
    {
        return;
    }

    QMenu* repairs = nullptr;
    for (const auto& [name, value] : _extra_port_mapping)
    {
        if (IsScriptAttribute(name) || NodeAttributeWarning(_model, name, value).isEmpty())
        {
            continue;
        }
        if (!repairs)
        {
            repairs = menu->addMenu(tr("Fix unknown ports"));
        }
        auto* port = repairs->addMenu(name);
        for (const auto& [replacement, widget] : _ports_widgets)
        {
            if (_explicit_ports.count(replacement) != 0 || !BT::IsAllowedPortName(replacement.toStdString()))
            {
                continue;
            }
            connect(port->addAction(tr("Use '%1'").arg(replacement)), &QAction::triggered, this,
                    [this, name, replacement, value] {
                removeExtraMapping(name);
                setPortMapping(replacement, value);
                updateNodeSize();
                emit parameterUpdated(replacement, nullptr);
            });
        }
        connect(port->addAction(tr("Remove mapping")), &QAction::triggered, this, [this, name] {
            removeExtraMapping(name);
            updateNodeSize();
            emit parameterUpdated(name, nullptr);
        });
    }
}

void BehaviorTreeDataModel::editScripts(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Scripts for %1").arg(instanceName()));
    dialog.resize(640, 455);
    auto* layout = new QVBoxLayout(&dialog);
    auto* tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);

    struct ScriptField
    {
        QString key;
        QPlainTextEdit* input;
        int tab;
    };
    std::vector<ScriptField> fields;
    auto addTab = [&](const QString& name, const auto& keys) {
        auto* tab = new QWidget(tabs);
        auto* form = new QFormLayout(tab);
        const auto tab_index = tabs->addTab(tab, name);
        for (const auto& key : keys)
        {
            const auto attribute = QString::fromStdString(key);
            auto* field = new QPlainTextEdit(tab);
            field->setObjectName("nodeScript" + attribute);
            field->setFixedHeight(52);
            if (auto value = _extra_port_mapping.find(attribute); value != _extra_port_mapping.end())
            {
                field->setPlainText(value->second);
            }
            fields.push_back({attribute, field, tab_index});
            form->addRow(attribute, field);
        }
    };
    addTab(tr("Before execution"), BT::PreCondNames);
    addTab(tr("After execution"), BT::PostCondNames);

    auto* error = new QLabel(&dialog);
    error->setObjectName("nodeScriptError");
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    error->setStyleSheet("color: #c23040;");
    error->hide();
    layout->addWidget(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        for (const auto& [key, field, tab] : fields)
        {
            const auto script = field->toPlainText();
            if (script.trimmed().isEmpty())
            {
                continue;
            }
            const auto warning = NodeAttributeWarning(_model, key, script);
            if (!warning.isEmpty())
            {
                error->setText(warning);
                error->show();
                tabs->setCurrentIndex(tab);
                field->setFocus();
                return;
            }
        }
        dialog.accept();
    });

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }
    bool changed = false;
    for (const auto& [key, field, tab] : fields)
    {
        const auto value = field->toPlainText();
        const auto existing = _extra_port_mapping.find(key);
        if (value.trimmed().isEmpty())
        {
            if (existing != _extra_port_mapping.end())
            {
                removeExtraMapping(key);
                changed = true;
            }
        }
        else if (existing == _extra_port_mapping.end() || existing->second != value)
        {
            setPortMapping(key, value);
            changed = true;
        }
    }
    if (changed)
    {
        updateNodeSize();
        emit parameterUpdated(tr("Node scripts"), nullptr);
    }
}

bool BehaviorTreeDataModel::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::Paint && obj == _caption_logo_left && _icon_renderer)
    {
        QPainter paint(_caption_logo_left);
        _icon_renderer->render(&paint);
    }
    return NodeDataModel::eventFilter(obj, event);
}


void BehaviorTreeDataModel::setInstanceName(const QString &name)
{
    _instance_name = name;
    _line_edit_name->setText( name );

    updateNodeSize();
    emit instanceNameChanged();
}


void BehaviorTreeDataModel::onHighlightPortValue(QString value)
{
    for( const auto& it:  _ports_widgets)
    {
        if( auto line_edit = dynamic_cast<QLineEdit*>(it.second) )
        {
            QString line_str = line_edit->text();
            if( !value.isEmpty() && line_str == value )
            {
                line_edit->setStyleSheet("color: rgb(30,30,30); "
                                         "background-color: #ffef0b; "
                                         "border: 0px; ");
            }
            else{
                line_edit->setStyleSheet("color: rgb(30,30,30); "
                                         "background-color: rgb(200,200,200); "
                                         "border: 0px; ");
            }
        }
    }
}

void GrootLineEdit::mouseDoubleClickEvent(QMouseEvent *ev)
{
    //QLineEdit::mouseDoubleClickEvent(ev);
    emit doubleClicked();
}

void GrootLineEdit::focusOutEvent(QFocusEvent *ev)
{
    QLineEdit::focusOutEvent(ev);
    emit lostFocus();
}
