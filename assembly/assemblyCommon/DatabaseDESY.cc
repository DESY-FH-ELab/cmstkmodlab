/////////////////////////////////////////////////////////////////////////////////
//                                                                             //
//               Copyright (C) 2011-2025 - The DESY CMS Group                  //
//                           All rights reserved                               //
//                                                                             //
//      The CMStkModLab source code is licensed under the GNU GPL v3.0.        //
//      You have the right to modify and/or redistribute this source code      //
//      under the terms specified in the license, which may be found online    //
//      at http://www.gnu.org/licenses or at License.txt.                      //
//                                                                             //
/////////////////////////////////////////////////////////////////////////////////

#include <DatabaseDESY.h>

#include <ApplicationConfig.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QJsonArray>
#include <QByteArray>
#include <QNetworkReply>
#include <QEventLoop>
#include <QMessageBox>
#include <QTextDocumentFragment>
#include <QRegularExpression>

#include <iostream>
#include <math.h>
#include <nqlogger.h>

DatabaseDESY::DatabaseDESY(QObject *parent, QString base_url, QString token)
 : VDatabase(parent)
 , process_dbid_(-1)
 , module_name_("")
{
    // Initialise stuff!
    network_access_mgr_ = new QNetworkAccessManager(this);

    network_access_mgr_->setTransferTimeout(5000);

    base_url_ = QUrl(base_url);

    base_request_ = QNetworkRequest();
    base_request_.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    base_request_.setRawHeader("Authorization", ("Token " + token).toUtf8());

    NQLog("DatabaseDESY", NQLog::Debug) << "constructed";
}

DatabaseDESY::~DatabaseDESY()
{
}

bool DatabaseDESY::validate_module_ID(QString module_name)
{
    // Check whether the module name meets the conventions
    QRegularExpression re("PS_(?<flavour>\\d\\d)_DSY-\\d\\d\\d\\d\\d");
    QRegularExpressionMatch match = re.match(module_name);
    if (match.hasMatch()) {
        QString flavour_str = match.captured("flavour");

        std::set<QString> possible_flavours{"16", "26", "40"};
        if(!possible_flavours.count(flavour_str)) {
            error_message("\"register_module_name\" (registering): Module flavour is not valid. Possible flavours: 16, 26, 40.");
            return false;
        }

        ApplicationConfig* config = ApplicationConfig::instance();
        auto flavour = flavour_str.toInt() / 10.;
        auto spacer_thickness = config->getValue<double>("parameters", "Thickness_Spacer");

        if(fabs(flavour - 0.8 - spacer_thickness) > 0.05) {
            error_message("\"register_module_name\" (registering): Module name does not match spacer thickness. Please check module name or spacer thickness.");
            return false;
        }
    } else {
        error_message("Module name does not meet conventions: PS_XX_DSY-YYYYY");
        return false;
    }

    return true;
}

bool DatabaseDESY::register_module_name(QString module_name, QString operator_name)
{
    // Check whether module exists in DB - it should not!
    try{
        int return_dbid = get_ID_from_name(module_name, "PS_module");
        error_message(QString("Module %1 already exists in the database (ID: %2). Cannot register module with this name.").arg(module_name).arg(return_dbid));
        return false;
    } catch(BadResultException bre){
        error_message("\"register_module_name\" (registering): " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        NQLog("DatabaseDESY", NQLog::Message) << "\"register_module_name\": " << pdnee.what();
    }

    // Register Module
    QUrl url_register = base_url_;
    url_register.setPath("/api/part/");

    auto request_register = base_request_;
    request_register.setUrl(url_register);

    QJsonObject data_register;
    data_register["name"] = module_name;
    data_register["group"] = "Production";
    data_register["structure"] = "PS_module";
    data_register["manufacturer"] = "DESY";
    data_register["contact"] = operator_name;
    data_register["date"] = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");

    try{
        auto reply_data_register = this->post(request_register, data_register);

        if(reply_data_register.isEmpty()){
            error_message("Did not receive expected data structure (register module).");
            return false;
        }

        module_dbid_ = reply_data_register.value("id").toInt();
        module_name_ = module_name;
        NQLog("DatabaseDESY", NQLog::Message) << "Registered Module with name " << module_name_ << " and ID " << module_dbid_;

    } catch(BadReplyException bre){
        error_message("\"register_module_name\" (registering): " + QString::fromUtf8(bre.what()));
        return false;
    }

    // Start assembly process
    QUrl url_start = base_url_;
    url_start.setPath("/ph2production/psmoduleprocess/start");

    auto request_start = base_request_;
    request_start.setUrl(url_start);

    QJsonObject data_start;
    data_start["parent_part"] = QJsonValue(module_dbid_);

    try{
        auto reply_data_start = this->post(request_start, data_start);
        if(reply_data_start.isEmpty()){
            error_message("Did not receive expected data structure (start process).");
            return false;
        }

        process_dbid_ = reply_data_start.value("process_id").toInt();
        NQLog("DatabaseDESY", NQLog::Message) << "Started assembly process with ID " << process_dbid_;
    } catch(BadReplyException bre){
        error_message("\"register_module_name\": (start assembly process) " + QString::fromUtf8(bre.what()));
        return false;
    }

    return true;
}

bool DatabaseDESY::MaPSA_to_BP(QString module_name, QString MaPSA_name, QString BP_name, QString glue_name, QString comment)
{
    if(!module_name_.isEmpty() && module_name != module_name_){
      error_message("Could not perform step \"Take PSs\": Module ID has changed since the beginning of the assembly procesure: "
        + module_name_ + " -> " + module_name);
      return false;
    }

    try{
        // Get MaPSA_dbib_ from MaPSA_name_
        int return_dbid = get_ID_from_name(MaPSA_name, "MaPSA");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained MaPSA ID (\"Take MaPSA\"): " << return_dbid;
        MaPSA_dbid_ = return_dbid;
        MaPSA_name_ = MaPSA_name;

        // Get BP_dbib_ from BP_name_
        int return_MaPSA_dbid = get_ID_from_name(BP_name, "PS%20Baseplate");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained Baseplate ID (\"Glue MaPSA to Baseplate\"): " << return_MaPSA_dbid;
        BP_dbid_ = return_MaPSA_dbid;
        BP_name_ = BP_name;

        // Get Glue1_dbib_ from glue_name
        auto return_glue_dbid = validate_glue_mixture(glue_name);
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained Glue ID (\"Glue MaPSA to Baseplate\"): " << return_glue_dbid;
        Glue1_dbid_ = return_glue_dbid;


        // // Take MaPSA
        // Get Task ID
        int task_id = get_next_task(module_name, "take_mapsa");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained next task (\"Take MaPSA\") with ID " << task_id;

        // Assign Task
        assign_task(task_id);
        NQLog("DatabaseDESY", NQLog::Message) << "Assigned next task (\"Take MaPSA\") with ID " << task_id;

        // Perform Task
        QJsonObject data_perform;
        data_perform["comment"] = comment;
        data_perform["part"] = QJsonValue(MaPSA_dbid_);

        perform_task(task_id, data_perform);
        NQLog("DatabaseDESY", NQLog::Message) << "Performed task (\"Take MaPSA\") with ID " << task_id;

    } catch(BadResultException bre){
        error_message("Could not perform step \"Take MaPSA\": " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        error_message("Could not perform step \"Take MaPSA\": " + QString::fromUtf8(pdnee.what()));
        return false;
    }

    try{
        // // Glue MaPSA to BP
        // Get Task ID
        int task_id = get_next_task(module_name, "glue_mapsa_to_baseplate");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained next task (\"Glue MaPSA to Baseplate\") with ID " << task_id;

        // Assign Task
        assign_task(task_id);
        NQLog("DatabaseDESY", NQLog::Message) << "Assigned next task (\"Glue MaPSA to Baseplate\") with ID " << task_id;

        // Perform Task
        QJsonObject data_perform;
        data_perform["comment"] = comment;
        data_perform["part"] = QJsonValue(BP_dbid_);
        data_perform["glue"] = QJsonValue(Glue1_dbid_);

        perform_task(task_id, data_perform);
        NQLog("DatabaseDESY", NQLog::Message) << "Performed task (\"Glue MaPSA to Baseplate\") with ID " << task_id;

    } catch(BadResultException bre){
        error_message("Could not perform step \"Glue MaPSA to Baseplate\": " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        error_message("Could not perform step \"Glue MaPSA to Baseplate\": " + QString::fromUtf8(pdnee.what()));
        return false;
    }

    return true;
}

bool DatabaseDESY::PSs_to_spacers(QString module_name, QString PSs_name, QString glue_name, QString spacer_thickness, QString comment)
{
    if(!module_name_.isEmpty() && module_name != module_name_){
      error_message("Could not perform step \"Take PSs\": Module ID has changed since the beginning of the assembly procesure: "
         + module_name_ + " -> " + module_name);
      return false;
    }

    try{
        // Get PSs_dbib_ from PSs_name_
        int return_dbid = get_ID_from_name(PSs_name, "PSs%20Sensor");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained PSs ID (\"Take PSs\"): " << return_dbid;
        PSs_dbid_ = return_dbid;
        PSs_name_ = PSs_name;

        // Get Glue2_dbib_ from glue_name
        auto return_glue_dbid = validate_glue_mixture(glue_name);
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained Glue ID (\"Glue PSs to Spacers\"): " << return_glue_dbid;
        Glue2_dbid_ = return_glue_dbid;

        // // Take PSs
        // Get Task ID
        int task_id = get_next_task(module_name, "take_pss");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained next task (\"Take PSs\") with ID " << task_id;

        // Assign Task
        assign_task(task_id);
        NQLog("DatabaseDESY", NQLog::Message) << "Assigned next task (\"Take PSs\") with ID " << task_id;

        // Perform Task
        QJsonObject data_perform;
        data_perform["comment"] = comment;
        data_perform["part"] = QJsonValue(PSs_dbid_);

        perform_task(task_id, data_perform);
        NQLog("DatabaseDESY", NQLog::Message) << "Performed task (\"Take PSs\") with ID " << task_id;

    } catch(BadResultException bre){
        error_message("Could not perform step \"Take PSs\": " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        error_message("Could not perform step \"Take PSs\": " + QString::fromUtf8(pdnee.what()));
        return false;
    }

    try{
        // // Glue PSs to Spacers
        // Get Task ID
        int task_id = get_next_task(module_name, "glue_pss_to_spacers");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained next task (\"Glue PSs to Spacers\") with ID " << task_id;

        // Assign Task
        assign_task(task_id);
        NQLog("DatabaseDESY", NQLog::Message) << "Assigned next task (\"Glue PSs to Spacers\") with ID " << task_id;

        // Perform Task
        QJsonObject data_perform;
        data_perform["comment"] = comment;
        data_perform["glue"] = QJsonValue(Glue2_dbid_);

        perform_task(task_id, data_perform);
        NQLog("DatabaseDESY", NQLog::Message) << "Performed task (\"Glue PSs to Spacers\") with ID " << task_id;

    } catch(BadResultException bre){
        error_message("Could not perform step \"Glue PSs to Spacers\": " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        error_message("Could not perform step \"Glue PSs to Spacers\": " + QString::fromUtf8(pdnee.what()));
        return false;
    }

    try{
        // // Add spacer thickness info to module
        // First fetch the gradeinfo value of the module
        auto full_json = get_part_json(module_name_ ,"PS_module");
        NQLog("DatabaseDESY", NQLog::Message) << "Full JSON object: " << QString::fromUtf8(QJsonDocument(full_json).toJson(QJsonDocument::Compact));
        if(!full_json.contains("gradeinfo")) {
            error_message("Module Information is incomplete. Cannot add spacer thickness information in database. Please continue, but consult an expert.");
            return true;
        }

        auto gradeinfo_json = full_json.value("gradeinfo").toObject();
        NQLog("DatabaseDESY", NQLog::Message) << "Full JSON gradeinfo object before: " << QString::fromUtf8(QJsonDocument(gradeinfo_json).toJson(QJsonDocument::Compact));

        if(gradeinfo_json.contains("spacer_thickness")) {
            error_message("Spacer thickness is already set to module. This will not be overwritten. Please continue, but consult an expert.");
            return true;
        }

        // Now insert the spacer tickness and patch upstream part information

        gradeinfo_json.insert("spacer_thickness", QJsonValue(spacer_thickness.toDouble()));

        NQLog("DatabaseDESY", NQLog::Message) << "Full JSON gradeinfo object after: " << QString::fromUtf8(QJsonDocument(gradeinfo_json).toJson(QJsonDocument::Compact));

        patch_part(full_json.value("id").toInt(), "gradeinfo", gradeinfo_json);
    } catch(...) {
        error_message("Could not perform step \"Glue PSs to Spacers\": Adding spacer thickness info to module did not work.");
    }

    return true;
}

bool DatabaseDESY::PSs_to_MaPSA(QString module_name, QString glue_name, QString comment)
{

    if(!module_name_.isEmpty() && module_name != module_name_){
      error_message("Could not perform step \"Take PSs\": Module ID has changed since the beginning of the assembly procesure: "
        + module_name_ + " -> " + module_name);
      return false;
    }

    try{
        // // Glue PSs to MaPSA
        // Get Glue3_dbib_ from glue_name
        auto return_glue_dbid = validate_glue_mixture(glue_name);
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained Glue ID (\"Glue PSs to MaPSA\"): " << return_glue_dbid;
        Glue3_dbid_ = return_glue_dbid;

        // Get Task ID
        int task_id = get_next_task(module_name, "glue_pss_to_mapsa");
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained next task (\"Glue PSs to MaPSA\") with ID " << task_id;

        // Assign Task
        assign_task(task_id);
        NQLog("DatabaseDESY", NQLog::Message) << "Assigned next task (\"Glue PSs to MaPSA\") with ID " << task_id;

        // Perform Task
        QJsonObject data_perform;
        data_perform["comment"] = comment;
        data_perform["glue"] = QJsonValue(Glue3_dbid_);

        perform_task(task_id, data_perform);
        NQLog("DatabaseDESY", NQLog::Message) << "Performed task (\"Glue PSs to MaPSA\") with ID " << task_id;

    } catch(BadResultException bre){
        error_message("Could not perform step \"Glue PSs to MaPSA\": " + QString::fromUtf8(bre.what()));
        return false;
    } catch(PartDoesNotExistException pdnee){
        error_message("Could not perform step \"Glue PSs to MaPSA\": " + QString::fromUtf8(pdnee.what()));
        return false;
    }

    return true;
}

QJsonObject DatabaseDESY::post(QNetworkRequest request, QJsonObject json_object, bool is_patch)
{
    QJsonDocument json_doc(json_object);
    QByteArray bytedata = json_doc.toJson();

    QNetworkReply *reply;
    if(is_patch) {
        reply = network_access_mgr_->sendCustomRequest(request, "PATCH", bytedata);
    } else {
        reply = network_access_mgr_->post(request, bytedata);
    }

    QEventLoop loop;
    connect(reply, SIGNAL(finished()), &loop, SLOT(quit()));
    loop.exec();

    if(reply->error() == QNetworkReply::NoError){
        auto read_message = reply->readAll();

        QJsonDocument reply_document = QJsonDocument::fromJson(read_message);
        QJsonObject reply_object = reply_document.object();

        return reply_object;
    }
    else{
        QString err = reply->errorString();
        QString full_reply = QString::fromUtf8(reply->readAll());
        NQLog("DatabaseDESY", NQLog::Warning) << "post - returned error message: " << err;
        NQLog("DatabaseDESY", NQLog::Warning) << "post - replied: " << full_reply;

        throw BadReplyException(err, full_reply);
    }

    reply->deleteLater();
    return QJsonObject();
}

QJsonObject DatabaseDESY::get(QNetworkRequest request)
{
    QNetworkReply *reply = network_access_mgr_->get(request);

    QEventLoop loop;
    connect(reply, SIGNAL(finished()), &loop, SLOT(quit()));
    loop.exec();

    if(reply->error() == QNetworkReply::NoError){
        auto read_message = reply->readAll();

        QJsonDocument reply_document = QJsonDocument::fromJson(read_message);
        QJsonObject reply_object = reply_document.object();

        return reply_object;
    }
    else{
        QString err = reply->errorString();
        QString full_reply = QString::fromUtf8(reply->readAll());
        NQLog("DatabaseDESY", NQLog::Warning) << "get - returned error message: " << err;
        NQLog("DatabaseDESY", NQLog::Warning) << "get - replied: " << full_reply;

        throw BadReplyException(err, full_reply);
    }

    reply->deleteLater();
    return QJsonObject();
}

int DatabaseDESY::get_next_task(QString module_name, QString task_name)
{
    if(process_dbid_==-1){
      NQLog("DatabaseDESY", NQLog::Message) << "No Process ID known yet. Obtaining process ID from DB ...";

      process_dbid_ = get_processID_from_name(module_name);
    }

    QUrl url_gettask = base_url_;
    url_gettask.setPath("/ph2production/api/task/");
    url_gettask.setQuery(QString("status=NEW&process=%1").arg(process_dbid_));

    auto request_gettask = base_request_;
    request_gettask.setUrl(url_gettask);

    try{
        auto reply_data_gettask = this->get(request_gettask);

        auto n_tasks = reply_data_gettask.value("count").toInt();
        if(n_tasks == 0)
        {
            throw BadResultException("\"get_next_task\" failed to obtain task ID - no such task in DB.");
        } else if(n_tasks > 1){
            throw BadResultException("\"get_next_task\" failed to obtain task ID - more than one task found in DB.");
        }

        auto results_object = reply_data_gettask.value("results").toArray().at(0).toObject();

        if(results_object.value("flow_task") != task_name)
        {
            throw BadResultException(QString("\"get_next_task\" failed to obtain task ID - only task in status \"NEW\" is task %1").arg(results_object.value("flow_task").toString()));
        }

        int task_id = results_object.value("id").toInt();
        NQLog("DatabaseDESY", NQLog::Message) << "Obtained task with ID " << task_id;

        return task_id;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"get_next_task\": " << bre.what();
        throw BadResultException("\"get_next_task\" failed to obtain task ID - received bad reply from DB.");
    }
}

void DatabaseDESY::assign_task(int task_id)
{
    QUrl url_assigntask = base_url_;
    url_assigntask.setPath(QString("/ph2production/task/%1/assign").arg(task_id));

    auto request_assigntask = base_request_;
    request_assigntask.setUrl(url_assigntask);

    try{
        auto reply_data_assigntask = this->get(request_assigntask);

        if(!reply_data_assigntask.value("result").toBool()){
            throw BadResultException(QString("\"assign_task\" failed to assign task with ID %1").arg(task_id));
        }

        NQLog("DatabaseDESY", NQLog::Message) << "Assigned task with ID " << task_id;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"assign_task\": " << bre.what();
        throw BadResultException("\"assign_task\" failed to assign task with ID - received bad reply from DB.");
    }
}

void DatabaseDESY::perform_task(int task_id, QJsonObject data_performtask)
{
    QUrl url_performtask = base_url_;
    url_performtask.setPath(QString("/ph2production/task/%1/perform").arg(task_id));

    auto request_performtask = base_request_;
    request_performtask.setUrl(url_performtask);

    try{
        auto reply_data_performtask = this->post(request_performtask, data_performtask);

        if(!reply_data_performtask.value("result").toBool()){
            throw BadResultException(QString("\"perform_task\" failed to perform task with ID %1").arg(task_id));
        }

        NQLog("DatabaseDESY", NQLog::Message) << "Performed task with ID " << task_id;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"perform_task\": " << bre.what();
        throw BadResultException("\"perform_task\" failed to perform task with ID - received bad reply from DB.");
    }
}

bool DatabaseDESY::is_component_available(QString part_name, QString structure_name)
{
    QUrl url_check_component = base_url_;

    if(structure_name == "Glue")
    {
        auto glue_name_split = part_name.split('_');
        if(glue_name_split.size()!=2 || glue_name_split.at(0) != "Glue"){
            error_message(QString("Component of structure %1 could not be found in DB: %2. Details: invalid glue naming scheme.").arg(structure_name).arg(part_name));
            return false;
        } else {
            int glue_id = glue_name_split.at(1).toInt();

            url_check_component.setPath("/ph2production/api/glue/");
            url_check_component.setQuery(QString("id=%1").arg(glue_id));
        }
    } else {
        url_check_component.setPath("/api/part/");

        if(structure_name.isEmpty())
        {
            url_check_component.setQuery(QString("name=%1").arg(part_name));
        } else {
            url_check_component.setQuery(QString("name=%1&structure__name=%2").arg(part_name).arg(structure_name));
        }
    }

    auto request_check_component = base_request_;
    request_check_component.setUrl(url_check_component);

    try{
        auto reply_data_check_component = this->get(request_check_component);

        auto n_parts = reply_data_check_component.value("count").toInt();
        if(n_parts != 1)
        {
            if(structure_name == "MaPSA"){
                NQLog("DatabaseDESY", NQLog::Fatal) << QString("Component of structure %1 could not be found in DB: %2. Details: Number of parts with this name registered in DB: %3.").arg(structure_name).arg(part_name).arg(n_parts);
            }else{
                error_message(QString("Component of structure %1 could not be found in DB: %2. Details: Number of parts with this name registered in DB: %3.").arg(structure_name).arg(part_name).arg(n_parts));}
            return false;
        }

        auto results_object = reply_data_check_component.value("results").toArray().at(0).toObject();
        int part_id = results_object.value("id").toInt();
        NQLog("DatabaseDESY", NQLog::Message) << "Part " << part_name << " found. ID: " << part_id;

        return true;
    } catch(BadReplyException bre){
        error_message(QString("Component of structure %1 could not be found in DB: %2. Details: bad response from DB: " + QString::fromUtf8(bre.what())));
        return false;
    }
}

int DatabaseDESY::get_ID_from_name(QString part_name, QString structure_name)
{
    QUrl url_getid = base_url_;
    url_getid.setPath("/api/part/");

    if(structure_name.isEmpty())
    {
        url_getid.setQuery(QString("name=%1").arg(part_name));
    } else {
        url_getid.setQuery(QString("name=%1&structure__name=%2").arg(part_name).arg(structure_name));
    }

    auto request_getid = base_request_;
    request_getid.setUrl(url_getid);

    try{
        auto reply_data_getid = this->get(request_getid);

        auto n_parts = reply_data_getid.value("count").toInt();
        if(n_parts == 0)
        {
            throw PartDoesNotExistException(part_name, structure_name);
        } else if(n_parts > 1){
            throw BadResultException(QString("\"get_ID_from_name\" received unexpected result for part %1. Number of matching parts in DB: %2").arg(part_name).arg(n_parts));
        }

        auto results_object = reply_data_getid.value("results").toArray().at(0).toObject();
        int part_id = results_object.value("id").toInt();
        NQLog("DatabaseDESY", NQLog::Message) << "Part " << part_name << " found. ID: " << part_id;

        return part_id;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"get_ID_from_name\": " << bre.what();
        throw BadResultException(QString("\"get_ID_from_name\" failed get ID from part %1 - received bad reply from DB.").arg(part_name));
    }
}

int DatabaseDESY::get_processID_from_name(QString module_name)
{
    QUrl url_getprocess = base_url_;
    url_getprocess.setPath("/ph2production/api/psmoduleprocess/");

    url_getprocess.setQuery(QString("parent_part__name=%1").arg(module_name));

    auto request_getprocess = base_request_;
    request_getprocess.setUrl(url_getprocess);

    try{
        auto reply_data_getprocess = this->get(request_getprocess);

        auto n_parts = reply_data_getprocess.value("count").toInt();
        if(n_parts == 0)
        {
            throw ProcessDoesNotExistException(module_name);
        } else if(n_parts > 1){
            throw BadResultException(QString("\"get_processID_from_name\" received unexpected result for module %1. Number of matching processes in DB: %2").arg(module_name).arg(n_parts));
        }

        auto results_object = reply_data_getprocess.value("results").toArray().at(0).toObject();
        int process_id = results_object.value("id").toInt();
        NQLog("DatabaseDESY", NQLog::Message) << "Process for" << module_name << " found. Process ID: " << process_id;

        return process_id;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"get_processID_from_name\": " << bre.what();
        throw BadResultException(QString("\"get_processID_from_name\" failed get Process ID for module %1 - received bad reply from DB.").arg(module_name));
    }
}

QJsonObject DatabaseDESY::get_part_json(QString part_name, QString structure_name)
{
    QUrl url_getid = base_url_;
    url_getid.setPath("/api/part/");

    if(structure_name.isEmpty())
    {
        url_getid.setQuery(QString("name=%1").arg(part_name));
    } else {
        url_getid.setQuery(QString("name=%1&structure__name=%2").arg(part_name).arg(structure_name));
    }

    auto request_getid = base_request_;
    request_getid.setUrl(url_getid);

    try{
        auto reply_data = this->get(request_getid);

        NQLog("DatabaseDESY", NQLog::Message) << "Full JSON part object: " << QString::fromUtf8(QJsonDocument(reply_data).toJson(QJsonDocument::Compact));

        auto n_parts = reply_data.value("count").toInt();
        if(n_parts == 0)
        {
            throw PartDoesNotExistException(part_name, structure_name);
        } else if(n_parts > 1){
            throw BadResultException(QString("\"get_part_json\" received unexpected result for part %1. Number of matching parts in DB: %2").arg(part_name).arg(n_parts));
        }

        auto results_object = reply_data.value("results").toArray().at(0).toObject();

        return results_object;
    } catch(BadReplyException bre){
        NQLog("DatabaseDESY", NQLog::Fatal) << "\"get_part_json\": " << bre.what();
        throw BadResultException(QString("\"get_part_json\" failed get json data from part %1 - received bad reply from DB.").arg(part_name));
    } catch(PartDoesNotExistException pdnee){
        NQLog("DatabaseDESY", NQLog::Message) << "\"get_part_json\": " << pdnee.what();
    }
}

void DatabaseDESY::patch_part(int part_dbid, QString property_name, QJsonObject patched_value)
{
    // Register Module
    QUrl url_patch = base_url_;
    url_patch.setPath(QString("/api/part/%1/").arg(part_dbid));

    auto request_patch = base_request_;
    request_patch.setUrl(url_patch);

    QJsonObject data_patch;
    data_patch[property_name] = patched_value;

    try{
        auto reply_data_register = this->post(request_patch, data_patch, true);

        if(reply_data_register.isEmpty()){
            error_message("Did not receive expected data structure (register module).");
            return;
        }

        NQLog("DatabaseDESY", NQLog::Message) << "Patched part with ID " << module_dbid_;

    } catch(BadReplyException bre){
        error_message("\"patch_part\" (registering): " + QString::fromUtf8(bre.what()));
        return;
    }
}

int DatabaseDESY::validate_glue_mixture(QString glue_name)
{
    auto glue_name_split = glue_name.split('_');
    if(glue_name_split.size()!=2 || glue_name_split.at(0) != "Glue"){
        throw PartDoesNotExistException(glue_name, "Glue");
    } else {
        int glue_id = glue_name_split.at(1).toInt();

        QUrl url_validate_glue = base_url_;
        url_validate_glue.setPath("/ph2production/api/glue/");
        url_validate_glue.setQuery(QString("id=%1").arg(glue_id));

        auto request_validate_glue = base_request_;
        request_validate_glue.setUrl(url_validate_glue);

        try{
            auto reply_data_validate_glue = this->get(request_validate_glue);

            auto n_glues = reply_data_validate_glue.value("count").toInt();
            if(n_glues == 0)
            {
                throw PartDoesNotExistException(glue_name, "Glue");
            } else if(n_glues > 1){
                throw BadResultException(QString("\"validate_glue_mixture\" received unexpected result for glue %1. Number of matching glue mixtures in DB: %2").arg(glue_name).arg(n_glues));
            }

            NQLog("DatabaseDESY", NQLog::Message) << "Glue " << glue_name << " found. ID: " << glue_id;

            return glue_id;
        } catch(BadReplyException bre){
            NQLog("DatabaseDESY", NQLog::Fatal) << "\"validate_glue_mixture\": " << bre.what();
            throw BadResultException(QString("\"validate_glue_mixture\" failed validate glue for glue with name %1 - received bad reply from DB.").arg(glue_name));
        }
    }
}

void DatabaseDESY::error_message(QString message)
{
    NQLog("DatabaseDESY", NQLog::Fatal) << QTextDocumentFragment::fromHtml( message ).toPlainText();

    QMessageBox msgBox;
    msgBox.setWindowTitle(tr("Warning - Database"));
    msgBox.setText(message);
    msgBox.setStandardButtons(QMessageBox::Ok);
    int ret = msgBox.exec();
}
