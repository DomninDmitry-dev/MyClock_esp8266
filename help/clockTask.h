/*
 * clockTask.h
 *
 *  Created on: Mar 3, 2023
 *      Author: dmitry
 */

#ifndef HELP_CLOCKTASK_H_
#define HELP_CLOCKTASK_H_


void clockTask(void *pvParameters);
void setTimeRemote(struct tm newTime);
void setDateRemote(struct tm newDate);
void startSntp(void);
struct tm getDateTime(void);
void setBlank(bool state);
bool getBlank(void);


#endif /* HELP_CLOCKTASK_H_ */
